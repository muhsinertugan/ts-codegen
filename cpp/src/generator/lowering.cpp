// ===========================================================================
// Phase E — lowering implementation. See lowering.hpp.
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

namespace codegen_cli
{
    namespace
    {
        using namespace ts;

        struct LowerError : std::runtime_error
        {
            using std::runtime_error::runtime_error;
        };

        [[noreturn]] void fail(const std::string &message) { throw LowerError(message); }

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

        TsTypePtr node(TsType::Kind kind, std::string name = "", std::vector<TsTypePtr> args = {})
        {
            TsType t;
            t.kind = kind;
            t.name = std::move(name);
            t.args = std::move(args);
            return makeType(std::move(t));
        }

        TsTypePtr literalNode(const Literal &l)
        {
            TsType t;
            t.kind = TsType::Kind::Literal;
            t.literal = l;
            return makeType(std::move(t));
        }

        bool isKeyword(const TsTypePtr &t, const char *name)
        {
            return t->kind == TsType::Kind::Keyword && t->name == name;
        }

        // Types that look like data but don't survive JSON / JSI, with the fix.
        const char *unsupportedBuiltin(const std::string &name)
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
        std::string memberNameFor(const Literal &l)
        {
            if (l.kind != Literal::Kind::Number)
                return pascalCase(l.text);
            std::string out = "V";
            for (const char c : l.text)
                out += c == '-' ? std::string("Minus") : c == '.' ? std::string("_") : c == '+' ? std::string() : std::string(1, c);
            return out;
        }

        // JS ToInt32 for bitwise operators in enum initializers.
        std::int32_t toInt32(double d)
        {
            if (!std::isfinite(d))
                return 0;
            const double m = std::fmod(std::trunc(d), 4294967296.0);
            const std::uint32_t u = static_cast<std::uint32_t>(m < 0 ? m + 4294967296.0 : m);
            return static_cast<std::int32_t>(u);
        }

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

        class Lowerer
        {
        public:
            Lowerer(const std::vector<const TsFile *> &files, const ModuleResolver &resolve)
                : files_(files), resolveModule_(resolve) {}

            std::vector<LoweredFile> run()
            {
                registerDeclNames();
                for (const TsFile *f : files_)
                    for (const TsDecl &d : f->decls)
                        lowerDecl(*f, d);
                checkVariants();
                checkModules();

                std::vector<LoweredFile> out;
                for (const TsFile *f : files_)
                {
                    LoweredFile lf;
                    lf.path = f->path;
                    lf.errors = f->errors;
                    for (const std::string &e : errors_[f])
                        lf.errors.push_back(e);
                    boxRecursiveMembers(f);
                    lf.schemas = ordered(f);
                    lf.modules = modules_[f];
                    lf.includes = includesOf(f, lf.schemas, lf.modules);
                    out.push_back(std::move(lf));
                }
                checkIncludeCycles(out);
                return out;
            }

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

            const ModelSchema *lookup(const std::string &name) const
            {
                const auto it = byName_.find(name);
                return it == byName_.end() ? nullptr : it->second.second;
            }
            SchemaLookup lookupFn() const
            {
                return [this](const std::string &n)
                { return lookup(n); };
            }

            void addSchema(const TsFile *owner, ModelSchema s)
            {
                all_.push_back(std::move(s));
                ModelSchema *p = &all_.back();
                byName_[p->name] = {owner, p};
                perFile_[owner].push_back(p);
            }

            std::string uniqueName(const std::string &base, const TsFile *owner)
            {
                std::string name = cppIdentifier(base.empty() ? "Anonymous" : base);
                for (int i = 2; taken_.count(name) != 0; ++i)
                    name = cppIdentifier(base) + std::to_string(i);
                taken_[name] = owner;
                return name;
            }

            void registerDeclNames()
            {
                for (const TsFile *f : files_)
                    for (const TsDecl &d : f->decls)
                    {
                        // values and TurboModule specs (every one is `Spec`) aren't C++ types
                        if (d.kind == TsDecl::Kind::Const || d.name.empty() ||
                            (d.kind == TsDecl::Kind::Interface && extendsTurboModule(d)))
                            continue;
                        const auto it = taken_.find(d.name);
                        if (it != taken_.end() && it->second != f)
                            error(f, d.name + ": also declared in " + it->second->path +
                                         " (all generated types share namespace models, so names must be unique)");
                        else if (it != taken_.end())
                            error(f, d.name + ": declared twice");
                        else if (isCppKeyword(d.name) || cppIdentifier(d.name) != d.name)
                            error(f, d.name + ": not usable as a C++ type name");
                        taken_[d.name] = f;
                    }
            }

            // --- name resolution -------------------------------------------

            const TsFile *module(const TsFile &from, const std::string &spec, std::string *external = nullptr) const
            {
                const ModuleRef m = resolveModule_(from, spec);
                if (m.external && external)
                    *external = spec;
                return m.file;
            }

            std::optional<Sym> resolveExport(const TsFile &file, const std::string &name, int depth) const
            {
                if (depth > 32)
                    return std::nullopt;
                for (const TsExport &e : file.exports)
                {
                    if (e.exported != name)
                        continue;
                    if (e.from.empty())
                        return resolveName(file, e.local, nullptr);
                    if (const TsFile *target = module(file, e.from))
                        return resolveExport(*target, e.local, depth + 1);
                }
                for (const TsExport &e : file.exports)
                    if (e.local == "*" && e.exported.empty() && !e.from.empty())
                        if (const TsFile *target = module(file, e.from))
                            if (auto r = resolveExport(*target, name, depth + 1))
                                return r;
                return std::nullopt;
            }

            // `Name`, `Enum.Member`, `ns.Name`, `ns.Enum.Member`.
            std::optional<Sym> resolveName(const TsFile &file, const std::string &qualified, std::string *external) const
            {
                std::vector<std::string> parts;
                std::size_t start = 0;
                for (std::size_t dot; (dot = qualified.find('.', start)) != std::string::npos; start = dot + 1)
                    parts.push_back(qualified.substr(start, dot - start));
                parts.push_back(qualified.substr(start));

                std::optional<Sym> sym;
                std::size_t used = 1;
                if (const TsDecl *d = file.find(parts[0]); d != nullptr && d->kind != TsDecl::Kind::Namespace)
                    sym = Sym{&file, d, ""};
                else
                    for (const TsImport &imp : file.imports)
                    {
                        if (imp.local != parts[0])
                            continue;
                        const TsFile *target = module(file, imp.from, external);
                        if (target == nullptr)
                            return std::nullopt;
                        if (imp.imported == "*")
                        {
                            if (parts.size() < 2)
                                return std::nullopt;
                            sym = resolveExport(*target, parts[1], 0);
                            used = 2;
                        }
                        else
                            sym = resolveExport(*target, imp.imported, 0);
                        break;
                    }
                if (!sym)
                    return std::nullopt;
                if (parts.size() == used + 1 && sym->decl->kind == TsDecl::Kind::Enum)
                    sym->member = parts[used];
                else if (parts.size() != used)
                    return std::nullopt;
                return sym;
            }

            std::optional<Sym> resolveRef(const TsTypePtr &ref, const Ctx &c, std::string *external = nullptr) const
            {
                return resolveName(*c.file, ref->name, external);
            }

            // --- scoping -----------------------------------------------------

            static TsTypePtr scoped(const TsTypePtr &t, const Ctx &c)
            {
                switch (t->kind)
                {
                case TsType::Kind::Scoped:
                case TsType::Kind::ParamRef:
                case TsType::Kind::Literal:
                case TsType::Kind::Keyword:
                    return t;
                default:
                    break;
                }
                TsType s;
                s.kind = TsType::Kind::Scoped;
                s.args = {t};
                s.scope = c.file;
                s.bindings = c.bindings;
                return makeType(std::move(s));
            }

            static TsTypePtr scopedIn(const TsTypePtr &t, const TsFile *file, std::shared_ptr<const Bindings> bindings)
            {
                TsType s;
                s.kind = TsType::Kind::Scoped;
                s.args = {t};
                s.scope = file;
                s.bindings = std::move(bindings);
                return makeType(std::move(s));
            }

            // Strips Scoped wrappers and resolves bound type parameters.
            static std::pair<TsTypePtr, Ctx> unwrap(TsTypePtr t, Ctx c)
            {
                for (int guard = 0; guard < 128; ++guard)
                {
                    if (t->kind == TsType::Kind::Scoped)
                    {
                        c.file = t->scope;
                        c.bindings = t->bindings;
                        t = t->args[0];
                        continue;
                    }
                    if (t->kind == TsType::Kind::Ref && t->args.empty() && c.bindings &&
                        t->name.find('.') == std::string::npos)
                    {
                        const auto it = c.bindings->find(t->name);
                        if (it != c.bindings->end())
                        {
                            t = it->second;
                            continue;
                        }
                    }
                    break;
                }
                return {t, c};
            }

            std::shared_ptr<const Bindings> bindingsFor(const TsDecl &decl, const TsFile &declFile,
                                                        const std::vector<TsTypePtr> &args, const Ctx &caller)
            {
                if (decl.typeParams.empty())
                {
                    if (!args.empty())
                        fail("'" + decl.name + "' takes no type arguments");
                    return nullptr; // shared key for the lowering cache
                }
                if (args.size() > decl.typeParams.size())
                    fail("'" + decl.name + "' takes " + std::to_string(decl.typeParams.size()) + " type argument(s)");
                auto b = std::make_shared<Bindings>();
                for (std::size_t i = 0; i < decl.typeParams.size(); ++i)
                {
                    const TsTypeParam &p = decl.typeParams[i];
                    if (i < args.size())
                        (*b)[p.name] = scoped(args[i], caller);
                    else if (p.def)
                        (*b)[p.name] = scopedIn(p.def, &declFile, std::make_shared<Bindings>(*b));
                    else
                        fail("'" + decl.name + "' needs " + std::to_string(decl.typeParams.size()) + " type argument(s)");
                }
                return b;
            }

            // --- literal sets ----------------------------------------------

            const std::vector<FieldSchema> &enumMembers(const TsFile &file, const TsDecl &decl)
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

            static void addUnique(std::vector<Literal> &out, const Literal &l)
            {
                if (std::find(out.begin(), out.end(), l) == out.end())
                    out.push_back(l);
            }

            std::optional<std::vector<Literal>> literalSet(const TsTypePtr &t0, const Ctx &c0, bool allowEnum)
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

            std::optional<std::vector<Literal>> templateSet(const TsTypePtr &t, const Ctx &c)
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

            const TsDecl *constDecl(const TsTypePtr &query, const Ctx &c, const TsFile **file = nullptr) const
            {
                const auto sym = resolveName(*c.file, query->name, nullptr);
                if (!sym || sym->decl->kind != TsDecl::Kind::Const)
                    return nullptr;
                if (file)
                    *file = sym->file;
                return sym->decl;
            }

            std::optional<std::vector<Literal>> indexedLiteralSet(const TsTypePtr &t, const Ctx &c)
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

            std::optional<Literal> singleLiteral(const TsTypePtr &t, const Ctx &c)
            {
                auto s = literalSet(t, c, false);
                if (s && s->size() == 1)
                    return (*s)[0];
                return std::nullopt;
            }

            // --- object shapes -----------------------------------------------

            static void mergeInto(Shape &base, const Shape &extra, bool override)
            {
                for (const ShapeProp &p : extra.props)
                {
                    auto it = std::find_if(base.props.begin(), base.props.end(),
                                           [&](const ShapeProp &b)
                                           { return b.name == p.name; });
                    if (it == base.props.end())
                        base.props.push_back(p);
                    else if (override)
                        *it = p;
                    else if (typeText(it->type) != typeText(p.type))
                        fail("conflicting types for property '" + p.name + "' (" + typeText(it->type) + " vs " +
                             typeText(p.type) + ")");
                    else
                        it->optional = it->optional && p.optional;
                }
            }

            Shape interfaceShape(const TsDecl &decl, const TsFile *file, std::shared_ptr<const Bindings> bindings)
            {
                Shape shape;
                Ctx c;
                c.file = file;
                c.bindings = bindings;
                for (const TsTypePtr &ext : decl.extends)
                    mergeInto(shape, objectShape(scopedIn(ext, file, bindings), c), true);
                mergeInto(shape, objectShape(scopedIn(dataBody(decl), file, bindings), c), true);
                return shape;
            }

            // An interface body without its methods/signatures (lowerDecl reports
            // those), so the data properties still lower — and report their own errors.
            TsTypePtr dataBody(const TsDecl &decl)
            {
                const TsTypePtr &body = decl.type;
                if (body->kind != TsType::Kind::Object || body->unsupportedMembers.empty())
                    return body;
                auto it = dataBodies_.find(&decl);
                if (it == dataBodies_.end())
                {
                    TsType copy = *body;
                    copy.unsupportedMembers.clear();
                    it = dataBodies_.emplace(&decl, makeType(std::move(copy))).first;
                }
                return it->second;
            }

            Shape objectShape(const TsTypePtr &t0, const Ctx &c0)
            {
                DepthGuard guard(depth_);
                auto [t, c] = unwrap(t0, c0);
                Shape shape;
                switch (t->kind)
                {
                case TsType::Kind::Object:
                    if (!t->unsupportedMembers.empty())
                        fail(unsupportedMembersMessage(t));
                    if (t->indexKey)
                        fail("an index signature can't be part of a struct; use a Record<K, V> field");
                    for (const TsProp &p : t->props)
                        shape.props.push_back({p.name, p.optional, scoped(p.type, c)});
                    return shape;
                case TsType::Kind::Intersection:
                    for (const TsTypePtr &m : t->args)
                        mergeInto(shape, objectShape(scoped(m, c), c), false);
                    return shape;
                case TsType::Kind::Readonly:
                    return objectShape(scoped(t->args[0], c), c);
                case TsType::Kind::Mapped:
                    return mappedShape(t, c);
                case TsType::Kind::IndexedAccess:
                    return objectShape(indexedType(t, c), c);
                case TsType::Kind::Ref:
                {
                    if (const auto sym = resolveRef(t, c))
                    {
                        const TsDecl &d = *sym->decl;
                        if (d.kind == TsDecl::Kind::Interface)
                            return interfaceShape(d, sym->file, bindingsFor(d, *sym->file, t->args, c));
                        if (d.kind == TsDecl::Kind::Alias)
                            return objectShape(scopedIn(d.type, sym->file, bindingsFor(d, *sym->file, t->args, c)), c);
                        fail("'" + t->name + "' is not an object type");
                    }
                    const std::string &n = t->name;
                    if ((n == "Partial" || n == "Required" || n == "Readonly" || n == "NonNullable") && t->args.size() == 1)
                    {
                        shape = objectShape(scoped(t->args[0], c), c);
                        for (ShapeProp &p : shape.props)
                            p.optional = n == "Partial" ? true : n == "Required" ? false : p.optional;
                        return shape;
                    }
                    if ((n == "Pick" || n == "Omit") && t->args.size() == 2)
                    {
                        const Shape source = objectShape(scoped(t->args[0], c), c);
                        const auto keys = literalSet(scoped(t->args[1], c), c, true);
                        if (!keys)
                            fail(n + "<T, K>: K must be string literal keys, got '" + typeText(t->args[1]) + "'");
                        auto picked = [&](const std::string &name)
                        {
                            return std::any_of(keys->begin(), keys->end(), [&](const Literal &k)
                                               { return k.text == name; });
                        };
                        if (n == "Pick")
                            for (const Literal &k : *keys)
                                if (std::none_of(source.props.begin(), source.props.end(), [&](const ShapeProp &p)
                                                 { return p.name == k.text; }))
                                    fail("Pick<T, K>: '" + k.text + "' is not a property of " + typeText(t->args[0]));
                        for (const ShapeProp &p : source.props)
                            if (picked(p.name) == (n == "Pick"))
                                shape.props.push_back(p);
                        return shape;
                    }
                    if (n == "Record" && t->args.size() == 2)
                    {
                        const auto keys = literalSet(scoped(t->args[0], c), c, true);
                        if (!keys)
                            fail("Record<K, V> with open keys is a map, not a struct");
                        for (const Literal &k : *keys)
                            shape.props.push_back({k.text, false, scoped(t->args[1], c)});
                        return shape;
                    }
                    fail("'" + typeText(t) + "' is not an object type");
                }
                default:
                    fail("'" + typeText(t) + "' is not an object type");
                }
            }

            Shape mappedShape(const TsTypePtr &t, const Ctx &c)
            {
                if (t->mappedHasAs)
                    fail("key remapping ('as') in mapped types isn't supported");
                const TsTypePtr keysType = scoped(t->args[0], c);
                std::optional<Shape> source; // homomorphic: { [K in keyof T]: ... } keeps T's optionality
                {
                    auto [k, kc] = unwrap(keysType, c);
                    if (k->kind == TsType::Kind::Keyof)
                        try
                        {
                            source = objectShape(scoped(k->args[0], kc), kc);
                        }
                        catch (const LowerError &)
                        {
                        }
                }
                const auto keys = literalSet(keysType, c, true);
                if (!keys)
                    fail("mapped type over open keys is a map, not a struct");
                Shape shape;
                for (const Literal &k : *keys)
                {
                    auto b = std::make_shared<Bindings>(c.bindings ? *c.bindings : Bindings{});
                    (*b)[t->name] = literalNode({Literal::Kind::String, k.text});
                    bool optional = t->mappedOptional > 0;
                    if (t->mappedOptional == 0 && source)
                        for (const ShapeProp &p : source->props)
                            if (p.name == k.text)
                                optional = p.optional;
                    shape.props.push_back({k.text, optional, scopedIn(t->args[1], c.file, b)});
                }
                return shape;
            }

            // T["a"], T["a" | "b"], T[number] -> the (scoped) property / element type.
            TsTypePtr indexedType(const TsTypePtr &t, const Ctx &c)
            {
                const TsTypePtr objType = scoped(t->args[0], c);
                auto [idx, ic] = unwrap(scoped(t->args[1], c), c);
                if (isKeyword(idx, "number"))
                {
                    auto [o, oc] = unwrap(objType, c);
                    if (o->kind == TsType::Kind::Readonly)
                        std::tie(o, oc) = unwrap(scoped(o->args[0], oc), oc);
                    if (o->kind == TsType::Kind::Array)
                        return scoped(o->args[0], oc);
                    if (o->kind == TsType::Kind::Tuple)
                        return scoped(node(TsType::Kind::Union, "", o->args), oc);
                    if (o->kind == TsType::Kind::Ref && (o->name == "Array" || o->name == "ReadonlyArray") && o->args.size() == 1)
                        return scoped(o->args[0], oc);
                    if (o->kind == TsType::Kind::Ref)
                        if (const auto sym = resolveRef(o, oc); sym && sym->decl->kind == TsDecl::Kind::Alias)
                        {
                            TsType ia;
                            ia.kind = TsType::Kind::IndexedAccess;
                            ia.args = {scopedIn(sym->decl->type, sym->file, bindingsFor(*sym->decl, *sym->file, o->args, oc)), idx};
                            return indexedType(makeType(std::move(ia)), oc);
                        }
                    fail("'" + typeText(t) + "': [number] needs an array or tuple type");
                }
                const auto keys = literalSet(idx, ic, true);
                if (!keys)
                    fail("'" + typeText(t) + "': the index must be literal keys");
                const Shape shape = objectShape(objType, c);
                std::vector<TsTypePtr> types;
                for (const Literal &k : *keys)
                {
                    auto it = std::find_if(shape.props.begin(), shape.props.end(), [&](const ShapeProp &p)
                                           { return p.name == k.text; });
                    if (it == shape.props.end())
                        fail("'" + k.text + "' is not a property of " + typeText(t->args[0]));
                    types.push_back(it->type);
                }
                return types.size() == 1 ? types[0] : node(TsType::Kind::Union, "", types);
            }

            bool isObjectLike(const TsTypePtr &t, const Ctx &c)
            {
                try
                {
                    objectShape(t, c);
                    return true;
                }
                catch (const LowerError &)
                {
                    return false;
                }
            }

            static std::string unsupportedMembersMessage(const TsTypePtr &t)
            {
                std::string list;
                for (const std::string &m : t->unsupportedMembers)
                    list += (list.empty() ? "" : ", ") + m;
                return list + ": data models can't contain functions or signatures (callbacks belong in the TurboModule spec)";
            }

            // --- schema synthesis --------------------------------------------

            TypeRef enumFromLiterals(const std::vector<Literal> &lits, const std::string &base, const std::string &origin,
                                     const Ctx &c, bool exactName = false)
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

            std::vector<FieldSchema> lowerFields(const Shape &shape, const std::string &owner, const Ctx &c)
            {
                // A field may refer back to a non-object alias being lowered:
                // that recursion goes through a struct, which C++ can express.
                const std::set<std::string> savedAliases = std::move(aliasStack_);
                aliasStack_.clear();
                std::vector<FieldSchema> fields;
                std::set<std::string> cppNames;
                for (const ShapeProp &p : shape.props)
                {
                    try
                    {
                        FieldSchema f = lowerField(p, owner, c);
                        while (!cppNames.insert(f.cppName).second)
                            f.cppName += "_";
                        fields.push_back(std::move(f));
                    }
                    catch (const LowerError &e)
                    {
                        error(c.owner, owner + "." + p.name + ": " + e.what());
                    }
                }
                aliasStack_ = savedAliases;
                return fields;
            }

            // Does the top-level union of `t` contain null / undefined?
            void topNullish(const TsTypePtr &t0, const Ctx &c0, bool &hasNull, bool &hasUndefined)
            {
                auto [t, c] = unwrap(t0, c0);
                if (t->kind != TsType::Kind::Union)
                    return;
                for (const TsTypePtr &m : t->args)
                {
                    auto [u, uc] = unwrap(scoped(m, c), c);
                    if (isKeyword(u, "null"))
                        hasNull = true;
                    else if (isKeyword(u, "undefined") || isKeyword(u, "void"))
                        hasUndefined = true;
                    else if (u->kind == TsType::Kind::Union)
                        topNullish(u, uc, hasNull, hasUndefined);
                }
            }

            FieldSchema lowerField(const ShapeProp &p, const std::string &owner, const Ctx &c)
            {
                Ctx fc = c;
                fc.name = owner + pascalCase(p.name);
                fc.where = owner + "." + p.name;
                FieldSchema f;
                f.name = p.name;
                f.cppName = cppIdentifier(p.name);
                f.optional = p.optional;
                bool hasNull = false;
                bool hasUndefined = false;
                topNullish(p.type, c, hasNull, hasUndefined);
                if (hasUndefined && !hasNull)
                    f.optional = true; // `x: T | undefined` means the key may be left out, like `x?: T`
                if (!f.optional)
                    if (const auto lit = singleLiteral(p.type, fc))
                    {
                        f.constant = *lit;
                        return f;
                    }
                TypeRef t = lowerType(p.type, fc);
                if (f.optional && t.kind != TypeRef::Kind::Optional)
                    t = makeWrapper(TypeRef::Kind::Optional, std::move(t));
                f.type = std::move(t);
                return f;
            }

            TypeRef synthStruct(const Shape &shape, const std::string &base, const std::string &origin, const Ctx &c)
            {
                ModelSchema s;
                s.name = uniqueName(base, c.owner);
                s.cppKind = CppKind::Struct;
                s.origin = origin;
                s.fields = lowerFields(shape, s.name, c);
                for (const FieldSchema &f : s.fields)
                    forEachType(f.type, [&](const TypeRef &r)
                                {
                                    if (r.kind == TypeRef::Kind::TypeParam)
                                        fail("the inline type " + origin + " uses type parameter '" + r.name +
                                             "'; declare it as its own generic interface"); });
                const std::string name = s.name;
                addSchema(c.owner, std::move(s));
                return makeNamed(name);
            }

            TypeRef lowerKey(const TsTypePtr &t0, const Ctx &c0)
            {
                auto [t, c] = unwrap(t0, c0);
                if (isKeyword(t, "string"))
                    return makePrimitive("string");
                if (isKeyword(t, "number"))
                    return makePrimitive("number");
                if (t->kind == TsType::Kind::ParamRef)
                    fail("a Record key can't be a type parameter");
                if (t->kind == TsType::Kind::Ref)
                    if (const auto sym = resolveRef(t, c); sym && sym->member.empty())
                    {
                        if (sym->decl->kind == TsDecl::Kind::Enum)
                            return makeNamed(sym->decl->name);
                        if (sym->decl->kind == TsDecl::Kind::Alias && sym->decl->typeParams.empty())
                        {
                            if (literalSet(t, c, false))
                                return makeNamed(sym->decl->name);
                            return lowerKey(scopedIn(sym->decl->type, sym->file, nullptr), c);
                        }
                    }
                if (auto lits = literalSet(t, c, true))
                {
                    for (const Literal &l : *lits)
                        if (l.kind == Literal::Kind::Boolean)
                            fail("a Record key can't be boolean");
                    return enumFromLiterals(*lits, c.name + "Key", typeText(t), c);
                }
                if (t->kind == TsType::Kind::Template)
                    return makePrimitive("string"); // `prefix-${string}` keys
                fail("a Record key must be string, number, an enum or string literals; got '" + typeText(t) + "'");
            }

            TypeRef lowerType(const TsTypePtr &t0, const Ctx &c0)
            {
                DepthGuard guard(depth_);
                auto [t, c] = unwrap(t0, c0);
                const auto key = std::make_pair(t.get(), c.bindings.get());
                if (const auto it = lowered_.find(key); it != lowered_.end())
                    return it->second.type;
                TypeRef result = lowerUncached(t, c);
                lowered_[key] = {t, c.bindings, result};
                return result;
            }

            TypeRef lowerUncached(const TsTypePtr &t, const Ctx &c)
            {
                switch (t->kind)
                {
                case TsType::Kind::ParamRef:
                    return {TypeRef::Kind::TypeParam, t->name, {}, {}};
                case TsType::Kind::Keyword:
                    return lowerKeyword(t->name);
                case TsType::Kind::Literal:
                    return enumFromLiterals({t->literal}, c.name, typeText(t), c);
                case TsType::Kind::Ref:
                    return lowerRef(t, c);
                case TsType::Kind::Array:
                    return makeWrapper(TypeRef::Kind::Array, lowerType(scoped(t->args[0], c), c.child("Item")));
                case TsType::Kind::Tuple:
                {
                    TypeRef tuple{TypeRef::Kind::Tuple, "", {}, {}};
                    for (std::size_t i = 0; i < t->args.size(); ++i)
                    {
                        if (t->tupleFlags[i] != 0)
                            fail("optional and rest tuple elements aren't supported; use an array or a struct");
                        tuple.args.push_back(lowerType(scoped(t->args[i], c), c.child("Item" + std::to_string(i))));
                    }
                    return tuple;
                }
                case TsType::Kind::Union:
                    return lowerUnion(t, c);
                case TsType::Kind::Intersection:
                {
                    // Branded primitive: `string & { __brand: "UserId" }` is a string on the wire.
                    std::optional<std::string> primitive;
                    bool restAreObjects = true;
                    for (const TsTypePtr &m : t->args)
                    {
                        auto [u, uc] = unwrap(scoped(m, c), c);
                        if (u->kind == TsType::Kind::Keyword && (u->name == "string" || u->name == "number" || u->name == "boolean"))
                            primitive = u->name;
                        else if (u->kind != TsType::Kind::Object)
                            restAreObjects = false;
                    }
                    if (primitive && restAreObjects)
                        return makePrimitive(*primitive);
                    return synthStruct(objectShape(t, c), c.name, typeText(t), c);
                }
                case TsType::Kind::Object:
                    if (!t->unsupportedMembers.empty())
                        fail(unsupportedMembersMessage(t));
                    if (t->indexKey)
                    {
                        if (!t->props.empty())
                            fail("mixing named properties with an index signature isn't supported; move the dynamic part into its own Record<K, V> field");
                        return makeMap(lowerKey(scoped(t->indexKey, c), c), lowerType(scoped(t->indexValue, c), c.child("Value")));
                    }
                    if (t->props.empty())
                        return {TypeRef::Kind::Json, "", {}, {}}; // `{}`: any non-null value
                    return synthStruct(objectShape(t, c), c.name, typeText(t), c);
                case TsType::Kind::Function:
                    fail("functions can't be serialized — data models only (callbacks belong in the TurboModule spec)");
                case TsType::Kind::Keyof:
                case TsType::Kind::Template:
                case TsType::Kind::IndexedAccess:
                    if (auto lits = literalSet(t, c, true))
                        return enumFromLiterals(*lits, c.name, typeText(t), c);
                    if (t->kind == TsType::Kind::Template)
                        return makePrimitive("string"); // `${string}px` etc.: any string on the wire
                    if (t->kind == TsType::Kind::IndexedAccess)
                        return lowerType(indexedType(t, c), c);
                    fail("'" + typeText(t) + "' doesn't produce literal keys");
                case TsType::Kind::Readonly:
                    return lowerType(scoped(t->args[0], c), c);
                case TsType::Kind::TypeQuery:
                    fail("'" + typeText(t) + "' — typeof a value is only supported as keyof typeof X, (typeof X)[keyof typeof X] or (typeof X)[number]");
                case TsType::Kind::Conditional:
                    fail("conditional types aren't supported; write out the type it resolves to");
                case TsType::Kind::Mapped:
                {
                    if (literalSet(scoped(t->args[0], c), c, true))
                        return synthStruct(objectShape(t, c), c.name, typeText(t), c);
                    auto b = std::make_shared<Bindings>(c.bindings ? *c.bindings : Bindings{});
                    (*b)[t->name] = scoped(t->args[0], c);
                    return makeMap(lowerKey(scoped(t->args[0], c), c), lowerType(scopedIn(t->args[1], c.file, b), c.child("Value")));
                }
                case TsType::Kind::Scoped:
                case TsType::Kind::Unsupported:
                    break;
                }
                fail("'" + typeText(t) + "' isn't supported");
            }

            static TypeRef lowerKeyword(const std::string &k)
            {
                if (k == "string" || k == "number" || k == "boolean")
                    return makePrimitive(k);
                if (k == "any" || k == "unknown" || k == "object")
                    return {TypeRef::Kind::Json, "", {}, {}};
                if (k == "null" || k == "undefined" || k == "void")
                    fail("'" + k + "' on its own isn't data; use 'T | null' or an optional field");
                if (k == "never")
                    fail("'never' has no values");
                if (k == "bigint")
                    fail("bigint doesn't survive JSON or the JS number type; use number (if it fits in 2^53) or a string");
                if (k == "symbol")
                    fail("symbols can't be serialized");
                fail("polymorphic 'this' types aren't supported");
            }

            TypeRef lowerRef(const TsTypePtr &t, const Ctx &c)
            {
                std::string external;
                if (const auto sym = resolveRef(t, c, &external))
                {
                    const TsDecl &d = *sym->decl;
                    if (!sym->member.empty())
                    {
                        const auto lits = literalSet(t, c, false);
                        if (!lits)
                            fail("'" + t->name + "' is not a member of " + d.name);
                        return enumFromLiterals(*lits, c.name, t->name, c);
                    }
                    switch (d.kind)
                    {
                    case TsDecl::Kind::Enum:
                        if (!t->args.empty())
                            fail("enum '" + d.name + "' takes no type arguments");
                        return makeNamed(d.name);
                    case TsDecl::Kind::Interface:
                        return namedInstance(d, *sym->file, t->args, c);
                    case TsDecl::Kind::Alias:
                        if (d.typeParams.empty())
                        {
                            if (!t->args.empty())
                                fail("'" + d.name + "' takes no type arguments");
                            if (aliasStack_.count(d.name) != 0)
                                fail("recursive type alias '" + d.name + "' refers to itself outside an object type; "
                                                                          "C++ aliases can't be recursive — wrap the recursion in an interface (or use unknown)");
                            return makeNamed(d.name);
                        }
                        if (isTemplateAlias(d))
                            return namedInstance(d, *sym->file, t->args, c);
                        // generic non-object alias: expanded at each use
                        return lowerType(scopedIn(d.type, sym->file, bindingsFor(d, *sym->file, t->args, c)), c);
                    case TsDecl::Kind::Const:
                        fail("'" + d.name + "' is a value, not a type; use typeof " + d.name);
                    case TsDecl::Kind::Class:
                        fail("'" + d.name + "' is a class; models must be interfaces or type aliases");
                    case TsDecl::Kind::Namespace:
                        fail("'" + d.name + "' is a namespace");
                    }
                }
                const std::string &n = t->name;
                auto arg = [&](std::size_t i)
                { return scoped(t->args[i], c); };
                auto expectArgs = [&](std::size_t count)
                {
                    if (t->args.size() != count)
                        fail(n + " takes " + std::to_string(count) + " type argument(s)");
                };
                if (n == "Array" || n == "ReadonlyArray")
                {
                    expectArgs(1);
                    return makeWrapper(TypeRef::Kind::Array, lowerType(arg(0), c.child("Item")));
                }
                if (n == "Record")
                {
                    expectArgs(2);
                    return makeMap(lowerKey(arg(0), c), lowerType(arg(1), c.child("Value")));
                }
                if (n == "Readonly")
                {
                    expectArgs(1);
                    return lowerType(arg(0), c); // TS-only immutability
                }
                if (n == "Partial" || n == "Required" || n == "Pick" || n == "Omit")
                    return synthStruct(objectShape(t, c), c.name, typeText(t), c);
                if (n == "NonNullable")
                {
                    expectArgs(1);
                    TypeRef r = lowerType(arg(0), c);
                    return r.kind == TypeRef::Kind::Optional ? r.args[0] : r;
                }
                if (n == "Exclude" || n == "Extract" || n == "Uppercase" || n == "Lowercase" || n == "Capitalize" ||
                    n == "Uncapitalize")
                {
                    if (auto lits = literalSet(t, c, true))
                        return enumFromLiterals(*lits, c.name, typeText(t), c);
                    if (n == "Exclude" && t->args.size() == 2)
                    {
                        auto [e, ec] = unwrap(arg(1), c);
                        if (isKeyword(e, "null") || isKeyword(e, "undefined"))
                        {
                            TypeRef r = lowerType(arg(0), c);
                            return r.kind == TypeRef::Kind::Optional ? r.args[0] : r;
                        }
                    }
                    if (n != "Exclude" && n != "Extract" && t->args.size() == 1)
                        return lowerType(arg(0), c); // Uppercase<string> is still a string
                    fail(n + " is only supported over literal unions");
                }
                if (n == "Object")
                    return {TypeRef::Kind::Json, "", {}, {}};
                if (n == "String" || n == "Number" || n == "Boolean")
                {
                    std::string lower = n;
                    lower[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(lower[0])));
                    return makePrimitive(lower);
                }
                if (const char *reason = unsupportedBuiltin(n))
                    fail(n + ": " + reason);
                if (!external.empty())
                    fail("'" + n + "' comes from package '" + external +
                         "'; only types from relative imports of model files are supported");
                fail("unknown type '" + n + "' (not declared in this file, imported, or a supported built-in)");
            }

            static bool isTemplateAlias(const TsDecl &d)
            {
                if (d.typeParams.empty())
                    return false;
                const TsTypePtr &t = d.type;
                if (t->kind == TsType::Kind::Object)
                    return !t->indexKey && t->unsupportedMembers.empty() && !t->props.empty();
                // `T & { at: number }` would need to inherit from T: expanded per use instead
                if (t->kind == TsType::Kind::Intersection)
                    return std::all_of(t->args.begin(), t->args.end(), [&](const TsTypePtr &m)
                                       { return m->kind == TsType::Kind::Object ||
                                                (m->kind == TsType::Kind::Ref &&
                                                 std::none_of(d.typeParams.begin(), d.typeParams.end(), [&](const TsTypeParam &p)
                                                              { return p.name == m->name; })); });
                return false;
            }

            TypeRef namedInstance(const TsDecl &d, const TsFile &declFile, const std::vector<TsTypePtr> &args, const Ctx &c)
            {
                if (d.typeParams.empty())
                {
                    if (!args.empty())
                        fail("'" + d.name + "' takes no type arguments");
                    return makeNamed(d.name);
                }
                if (args.size() > d.typeParams.size())
                    fail("'" + d.name + "' takes " + std::to_string(d.typeParams.size()) + " type argument(s)");
                TypeRef r = makeNamed(d.name);
                for (std::size_t i = 0; i < args.size(); ++i)
                    r.args.push_back(lowerType(scoped(args[i], c), c.child("Arg" + std::to_string(i))));
                for (std::size_t i = args.size(); i < d.typeParams.size(); ++i)
                    if (!d.typeParams[i].def)
                        fail("'" + d.name + "' needs " + std::to_string(d.typeParams.size()) + " type argument(s)");
                (void)declFile;
                return r;
            }

            // --- unions --------------------------------------------------------

            void collectUnion(const TsTypePtr &t0, const Ctx &c0, bool deep, std::vector<TsTypePtr> &out,
                              bool &hasNull, bool &hasUndefined)
            {
                DepthGuard guard(depth_);
                auto [t, c] = unwrap(t0, c0);
                if (t->kind == TsType::Kind::Union)
                {
                    for (const TsTypePtr &m : t->args)
                        collectUnion(scoped(m, c), c, deep, out, hasNull, hasUndefined);
                    return;
                }
                if (isKeyword(t, "null"))
                {
                    hasNull = true;
                    return;
                }
                if (isKeyword(t, "undefined") || isKeyword(t, "void"))
                {
                    hasUndefined = true;
                    return;
                }
                if (deep && t->kind == TsType::Kind::Ref)
                    if (const auto sym = resolveRef(t, c); sym && sym->member.empty() && sym->decl->kind == TsDecl::Kind::Alias)
                    {
                        const TsDecl &d = *sym->decl;
                        const TsTypePtr target = scopedIn(d.type, sym->file, bindingsFor(d, *sym->file, t->args, c));
                        auto [inner, ic] = unwrap(target, c);
                        // flatten `type A = X | Y` into the outer union, but keep a
                        // named literal union (it is an enum of its own)
                        if (inner->kind == TsType::Kind::Union && (!d.typeParams.empty() || !literalSet(target, c, false)))
                        {
                            collectUnion(target, c, deep, out, hasNull, hasUndefined);
                            return;
                        }
                    }
                out.push_back(scoped(t, c));
            }

            bool isNamedAliasRef(const TsTypePtr &t, const Ctx &c)
            {
                if (t->kind != TsType::Kind::Ref)
                    return false;
                const auto sym = resolveRef(t, c);
                return sym && sym->member.empty() &&
                       ((sym->decl->kind == TsDecl::Kind::Alias && sym->decl->typeParams.empty()) ||
                        sym->decl->kind == TsDecl::Kind::Enum);
            }

            TypeRef lowerUnion(const TsTypePtr &t, const Ctx &c)
            {
                std::vector<TsTypePtr> direct;
                bool hasNull = false;
                bool hasUndefined = false;
                collectUnion(t, c, false, direct, hasNull, hasUndefined);
                auto wrap = [&](TypeRef r)
                {
                    if (!(hasNull || hasUndefined) || r.kind == TypeRef::Kind::Optional || r.kind == TypeRef::Kind::Json)
                        return r;
                    return makeWrapper(TypeRef::Kind::Optional, std::move(r));
                };
                if (direct.empty())
                    fail("a union of only null/undefined isn't data");
                if (direct.size() == 1)
                    return wrap(lowerType(direct[0], c));

                // all literals (incl. named literal aliases): one enum
                {
                    std::vector<Literal> lits;
                    bool allLiteral = true;
                    for (const TsTypePtr &m : direct)
                    {
                        auto s = literalSet(m, c, false);
                        if (!s)
                        {
                            allLiteral = false;
                            break;
                        }
                        for (const Literal &l : *s)
                            addUnique(lits, l);
                    }
                    if (allLiteral)
                    {
                        const bool allBool = std::all_of(lits.begin(), lits.end(), [](const Literal &l)
                                                         { return l.kind == Literal::Kind::Boolean; });
                        if (allBool)
                            return wrap(makePrimitive("boolean"));
                        return wrap(enumFromLiterals(lits, c.name, typeText(t), c));
                    }
                }

                std::vector<TsTypePtr> members;
                for (const TsTypePtr &m : direct)
                    collectUnion(m, c, true, members, hasNull, hasUndefined);

                bool hasString = false, hasNumber = false, hasBoolean = false;
                for (const TsTypePtr &m : members)
                {
                    auto [u, uc] = unwrap(m, c);
                    if (isKeyword(u, "any") || isKeyword(u, "unknown") || isKeyword(u, "object"))
                        return {TypeRef::Kind::Json, "", {}, {}};
                    hasString |= isKeyword(u, "string");
                    hasNumber |= isKeyword(u, "number");
                    hasBoolean |= isKeyword(u, "boolean");
                }

                // Build alternatives in TS order; literals collapse into one enum
                // placed where the first literal appeared.
                struct Pending
                {
                    TsTypePtr type;
                    bool literalGroup = false;
                };
                std::vector<Pending> order;
                std::vector<Literal> lits;
                std::vector<TsTypePtr> objects;
                bool trueLit = false, falseLit = false;
                for (const TsTypePtr &m : members)
                {
                    auto [u, uc] = unwrap(m, c);
                    if (u->kind == TsType::Kind::Keyword)
                    {
                        order.push_back({m});
                        continue;
                    }
                    if (!isNamedAliasRef(u, uc))
                        if (auto s = literalSet(m, c, false))
                        {
                            bool any = false;
                            for (const Literal &l : *s)
                            {
                                if (l.kind == Literal::Kind::Boolean)
                                    (l.text == "true" ? trueLit : falseLit) = true;
                                else if ((l.kind == Literal::Kind::String && hasString) || (l.kind == Literal::Kind::Number && hasNumber))
                                    continue; // absorbed by string / number
                                else
                                {
                                    addUnique(lits, l);
                                    any = true;
                                }
                            }
                            if (any && std::none_of(order.begin(), order.end(), [](const Pending &p)
                                                    { return p.literalGroup; }))
                                order.push_back({nullptr, true});
                            continue;
                        }
                    // a named string/number enum or literal alias is absorbed by string / number
                    if (isNamedAliasRef(u, uc))
                        if (auto s = literalSet(m, c, true))
                        {
                            const bool allStrings = std::all_of(s->begin(), s->end(), [](const Literal &l)
                                                                { return l.kind == Literal::Kind::String; });
                            const bool allNumbers = std::all_of(s->begin(), s->end(), [](const Literal &l)
                                                                { return l.kind == Literal::Kind::Number; });
                            if ((allStrings && hasString) || (allNumbers && hasNumber))
                                continue;
                        }
                    if (isObjectLike(m, c))
                        objects.push_back(m);
                    order.push_back({m});
                }
                if ((trueLit || falseLit) && !hasBoolean)
                {
                    hasBoolean = true;
                    order.push_back({makeType([]
                                              { TsType k; k.kind = TsType::Kind::Keyword; k.name = "boolean"; return k; }())});
                }

                // Discriminant: a property every object member has as a distinct literal.
                std::string disc;
                std::vector<Shape> shapes;
                for (const TsTypePtr &o : objects)
                    shapes.push_back(objectShape(o, c));
                if (objects.size() >= 2)
                {
                    for (const ShapeProp &candidate : shapes[0].props)
                    {
                        std::vector<Literal> values;
                        bool ok = true;
                        for (const Shape &s : shapes)
                        {
                            auto it = std::find_if(s.props.begin(), s.props.end(), [&](const ShapeProp &p)
                                                   { return p.name == candidate.name; });
                            std::optional<Literal> lit;
                            if (it != s.props.end() && !it->optional)
                                lit = singleLiteral(it->type, c);
                            if (!lit || std::find(values.begin(), values.end(), *lit) != values.end())
                            {
                                ok = false;
                                break;
                            }
                            values.push_back(*lit);
                        }
                        if (ok)
                        {
                            disc = candidate.name;
                            break;
                        }
                    }
                    if (disc.empty())
                        fail("a union of object types needs a property that tells them apart — the same literal-typed "
                             "property in each, e.g. kind: \"circle\" | kind: \"square\"");
                }

                TypeRef variant{TypeRef::Kind::Variant, disc, {}, c.name};
                std::set<std::string> seen;
                int optionIndex = 0;
                for (const Pending &p : order)
                {
                    TypeRef alt;
                    if (p.literalGroup)
                        alt = enumFromLiterals(lits, c.name + "Literal", typeText(t), c);
                    else
                    {
                        const auto objIt = std::find(objects.begin(), objects.end(), p.type);
                        auto [u, uc] = unwrap(p.type, c);
                        const bool namedStruct = u->kind == TsType::Kind::Ref && resolveRef(u, uc).has_value();
                        if (objIt != objects.end() && !namedStruct)
                        {
                            const Shape &shape = shapes[static_cast<std::size_t>(objIt - objects.begin())];
                            std::string base = c.name + "Object";
                            if (!disc.empty())
                                for (const ShapeProp &sp : shape.props)
                                    if (sp.name == disc)
                                        base = c.name + memberNameFor(*singleLiteral(sp.type, c));
                            alt = synthStruct(shape, base, typeText(u), c);
                        }
                        else
                            alt = lowerType(p.type, c.child("Option" + std::to_string(optionIndex++)));
                    }
                    if (alt.kind == TypeRef::Kind::Json)
                        return alt;
                    if (seen.insert(typeToCpp(alt)).second)
                        variant.args.push_back(std::move(alt));
                }
                if (variant.args.size() == 1)
                    return wrap(variant.args[0]);
                pendingVariants_.push_back({variant, c.where.empty() ? c.name : c.where, c.owner});
                return wrap(std::move(variant));
            }

            // Run once everything is lowered: every alternative's schema exists now.
            void checkVariants()
            {
                const SchemaLookup lk = lookupFn();
                for (const PendingVariant &pv : pendingVariants_)
                {
                    const TypeRef &v = pv.type;
                    std::map<std::string, std::vector<std::string>> byKind;
                    std::vector<const TypeRef *> objectAlts;
                    for (const TypeRef &alt : v.args)
                    {
                        const WireKinds k = wireKinds(alt, lk);
                        const std::string text = typeToCpp(alt);
                        if (k.any)
                        {
                            error(pv.owner, pv.where + ": union member '" + text +
                                                "' could be any value, so the union can't be decoded");
                            continue;
                        }
                        if (k.string)
                            byKind["string"].push_back(text);
                        if (k.number)
                            byKind["number"].push_back(text);
                        if (k.boolean)
                            byKind["boolean"].push_back(text);
                        if (k.array)
                            byKind["array"].push_back(text);
                        if (k.object)
                            objectAlts.push_back(&alt);
                    }
                    for (const auto &[kind, alts] : byKind)
                        if (alts.size() > 1)
                            error(pv.owner, pv.where + ": union members '" + alts[0] + "' and '" + alts[1] +
                                                "' are both " + (kind == "array" ? "arrays" : kind + "s") +
                                                " on the wire, so they can't be told apart; merge them into one type");
                    if (objectAlts.size() > 1)
                        for (const TypeRef *alt : objectAlts)
                        {
                            const ModelSchema *s = alt->kind == TypeRef::Kind::Named ? lk(alt->name) : nullptr;
                            if (s == nullptr || s->cppKind != CppKind::Struct || v.name.empty() || constantOf(*s, v.name) == nullptr)
                                error(pv.owner, pv.where + ": union member '" + typeToCpp(*alt) +
                                                    "' needs a literal '" + (v.name.empty() ? std::string("kind") : v.name) +
                                                    "' property to tell it apart from the other object members");
                        }
                }
            }

            // --- TurboModule specs (Phase F) ----------------------------------

            static bool extendsTurboModule(const TsDecl &d)
            {
                return std::any_of(d.extends.begin(), d.extends.end(), [](const TsTypePtr &e)
                                   { return e->kind == TsType::Kind::Ref && e->name == "TurboModule"; });
            }

            static std::string fileStem(const std::string &path)
            {
                std::string name = path.substr(path.find_last_of('/') + 1);
                for (const char *ext : {".d.ts", ".tsx", ".ts"})
                {
                    const std::string e = ext;
                    if (name.size() > e.size() && name.compare(name.size() - e.size(), e.size(), e) == 0)
                        return name.substr(0, name.size() - e.size());
                }
                return name;
            }

            // The non-null part of `T | null | undefined` (nullptr if there's
            // more than one), and whether null/undefined was in it.
            TsTypePtr withoutNullish(const TsTypePtr &t, const Ctx &c, bool &nullable)
            {
                std::vector<TsTypePtr> rest;
                bool hasNull = false;
                bool hasUndefined = false;
                collectUnion(t, c, false, rest, hasNull, hasUndefined);
                nullable = hasNull || hasUndefined;
                return rest.size() == 1 ? rest[0] : nullptr;
            }

            void lowerModule(const TsFile &file, const TsDecl &d)
            {
                ModuleSchema m;
                m.name = fileStem(file.path);
                const std::string label = m.name;
                if (m.name.rfind("Native", 0) != 0 || m.name.size() == 6)
                    error(&file, d.name + ": a TurboModule spec file's name must start with 'Native' (React Native's rule), got '" +
                                     m.name + "'");
                if (!d.typeParams.empty())
                    error(&file, d.name + ": a TurboModule spec can't be generic");
                const std::string base = m.name.size() > 6 ? m.name.substr(6) : m.name;

                std::vector<TsProp> members = d.type->methods;
                for (const TsProp &p : d.type->props)
                {
                    auto [u, uc] = unwrap(scopedIn(p.type, &file, nullptr), Ctx{});
                    if (u->kind == TsType::Kind::Function)
                        members.push_back({p.name, p.optional, u, p.doc});
                    else
                        error(&file, label + "." + p.name + ": a TurboModule spec may only contain methods");
                }
                if (d.type->indexKey)
                    error(&file, label + ": a TurboModule spec can't have an index signature");

                for (const TsProp &member : members)
                {
                    Ctx c;
                    c.file = &file;
                    c.owner = &file;
                    c.where = label + "." + member.name;
                    c.name = base + pascalCase(member.name);
                    try
                    {
                        m.methods.push_back(lowerMethod(member, c));
                    }
                    catch (const LowerError &e)
                    {
                        error(&file, c.where + ": " + e.what());
                    }
                }
                modules_[&file].push_back(std::move(m));
            }

            MethodSchema lowerMethod(const TsProp &member, const Ctx &c)
            {
                const TsTypePtr &f = member.type;
                if (member.optional)
                    fail("optional methods aren't supported");
                if (f->name.find("generic") != std::string::npos)
                    fail("generic methods aren't supported");
                if (f->args.empty())
                    fail("needs a return type");
                MethodSchema method;
                method.name = member.name;
                method.passthrough = member.doc.find("@passthrough") != std::string::npos;
                for (const TsProp &param : f->props)
                {
                    if (param.name.rfind("...", 0) == 0)
                        fail("rest parameters aren't supported");
                    ParamSchema p;
                    p.name = param.name;
                    Ctx pc = c;
                    pc.name = c.name + pascalCase(param.name);
                    pc.where = c.where + "(" + param.name + ")";
                    bool nullable = false;
                    const TsTypePtr inner = withoutNullish(scopedIn(param.type, c.file, nullptr), c, nullable);
                    p.optional = param.optional || nullable;
                    auto [u, uc] = inner ? unwrap(inner, c) : std::make_pair(TsTypePtr(), c);
                    if (u && u->kind == TsType::Kind::Function)
                    {
                        p.callback = true;
                        if (u->name != "function type")
                            fail("callback '" + param.name + "' must be a plain function type");
                        auto [r, rc] = unwrap(scoped(u->args[0], uc), uc);
                        if (!isKeyword(r, "void") && !isKeyword(r, "undefined"))
                            fail("callback '" + param.name + "' must return void (it is called asynchronously, so nothing can be returned)");
                        for (std::size_t i = 0; i < u->props.size(); ++i)
                        {
                            const TsProp &arg = u->props[i];
                            if (arg.name.rfind("...", 0) == 0 || arg.optional)
                                fail("callback '" + param.name + "' can't have optional or rest parameters");
                            p.callbackArgs.push_back(lowerType(scoped(arg.type, uc), pc.child(pascalCase(arg.name))));
                            p.callbackArgNames.push_back(arg.name);
                        }
                    }
                    else
                    {
                        TypeRef t = lowerType(scopedIn(param.type, c.file, nullptr), pc);
                        if (t.kind == TypeRef::Kind::Optional)
                        {
                            p.optional = true;
                            t = t.args[0];
                        }
                        p.type = std::move(t);
                    }
                    method.params.push_back(std::move(p));
                }
                auto [ret, rc] = unwrap(scopedIn(f->args[0], c.file, nullptr), c);
                if (isKeyword(ret, "void") || isKeyword(ret, "undefined"))
                    return method;
                Ctx retCtx = c;
                retCtx.name = c.name + "Result";
                if (ret->kind == TsType::Kind::Ref && ret->name == "Promise" && ret->args.size() == 1 && !resolveRef(ret, rc))
                {
                    method.promise = true;
                    auto [inner, ic] = unwrap(scoped(ret->args[0], rc), rc);
                    if (isKeyword(inner, "void") || isKeyword(inner, "undefined"))
                        fail("Promise<void> isn't supported; resolve a value (e.g. Promise<boolean>)");
                    method.returns = lowerType(scoped(ret->args[0], rc), retCtx);
                    if (method.returns->kind == TypeRef::Kind::Optional)
                        fail("a Promise can't resolve to an optional value; resolve null-free data or reject");
                    return method;
                }
                method.returns = lowerType(scoped(f->args[0], c), retCtx);
                return method;
            }

            // RN's generated spec converts each value with asString()/asObject()...
            // so every value must be exactly one JS kind.
            void checkModules()
            {
                const SchemaLookup lk = lookupFn();
                for (const auto &entry : modules_)
                    for (const ModuleSchema &m : entry.second)
                        for (const MethodSchema &method : m.methods)
                        {
                            const std::string where = m.name + "." + method.name;
                            auto check = [&](const TypeRef &t, const std::string &what)
                            {
                                if (looseSpecType(t, lk).empty())
                                    error(entry.first, where + ": " + what + " ('" + typeToCpp(t) +
                                                    "') can be more than one kind of JS value; React Native's generated spec "
                                                    "can't pass that through — wrap it in an object");
                            };
                            if (method.passthrough)
                            {
                                std::vector<std::pair<std::string, std::string>> decls;
                                auto rn = [&](const TypeRef &t, const std::string &what)
                                {
                                    std::string why;
                                    if (rnCodegenType(t, lk, decls, why).empty())
                                        error(entry.first, where + ": @passthrough " + what + " uses " + why +
                                                               ", which React Native's codegen can't express; remove @passthrough to type it");
                                };
                                for (const ParamSchema &p : method.params)
                                {
                                    if (!p.callback)
                                        rn(p.type, "parameter '" + p.name + "'");
                                    for (const TypeRef &a : p.callbackArgs)
                                        rn(a, "callback '" + p.name + "'");
                                }
                                if (method.returns)
                                    rn(*method.returns, "result");
                                continue;
                            }
                            for (const ParamSchema &p : method.params)
                            {
                                if (!p.callback)
                                    check(p.type, "parameter '" + p.name + "'");
                                for (std::size_t i = 0; i < p.callbackArgs.size(); ++i)
                                    check(p.callbackArgs[i], "argument " + std::to_string(i + 1) + " of callback '" + p.name + "'");
                            }
                            if (method.returns)
                            {
                                const TypeRef &r = method.returns->kind == TypeRef::Kind::Optional ? method.returns->args[0] : *method.returns;
                                check(r, "the result");
                            }
                        }
            }

            // --- declarations ------------------------------------------------

            void lowerDecl(const TsFile &file, const TsDecl &d)
            {
                Ctx c;
                c.file = &file;
                c.owner = &file;
                c.name = d.name;
                c.where = d.name;
                try
                {
                    switch (d.kind)
                    {
                    case TsDecl::Kind::Interface:
                    {
                        if (extendsTurboModule(d))
                        {
                            lowerModule(file, d);
                            return;
                        }
                        const TsTypePtr &body = d.type;
                        if (!body->unsupportedMembers.empty())
                            error(&file, d.name + ": " + unsupportedMembersMessage(body));
                        if (body->indexKey)
                        {
                            if (!body->props.empty() || !d.extends.empty())
                                fail("mixing named properties with an index signature isn't supported; move the dynamic part into its own Record<K, V> field");
                            if (!d.typeParams.empty())
                                fail("a generic dictionary interface isn't supported; use Record<K, V>");
                            // `interface Dict { [key: string]: V }` is a map
                            addAlias(file, d.name, lowerType(scopedIn(body, &file, nullptr), c));
                            return;
                        }
                        lowerStructDecl(file, d, [&](std::shared_ptr<const Bindings> b)
                                        { return interfaceShape(d, &file, b); });
                        return;
                    }
                    case TsDecl::Kind::Alias:
                        lowerAliasDecl(file, d, c);
                        return;
                    case TsDecl::Kind::Enum:
                    {
                        ModelSchema e;
                        e.name = d.name;
                        e.cppKind = CppKind::EnumClass;
                        e.fields = enumMembers(file, d);
                        addSchema(&file, std::move(e));
                        return;
                    }
                    case TsDecl::Kind::Class:
                        fail("classes aren't supported; declare the data as an interface");
                    case TsDecl::Kind::Namespace:
                        fail("namespaces aren't supported; declare the types at the top level");
                    case TsDecl::Kind::Const:
                        return;
                    }
                }
                catch (const LowerError &e)
                {
                    error(&file, d.name + ": " + e.what());
                }
            }

            template <typename ShapeFn>
            void lowerStructDecl(const TsFile &file, const TsDecl &d, ShapeFn shapeOf)
            {
                Ctx c;
                c.file = &file;
                c.owner = &file;
                c.name = d.name;
                c.where = d.name;
                ModelSchema s;
                s.name = d.name;
                s.cppKind = CppKind::Struct;
                auto b = std::make_shared<Bindings>();
                for (const TsTypeParam &p : d.typeParams)
                {
                    s.typeParams.push_back(p.name);
                    (*b)[p.name] = node(TsType::Kind::ParamRef, p.name);
                }
                for (const TsTypeParam &p : d.typeParams)
                {
                    std::optional<TypeRef> def;
                    if (p.def)
                        def = lowerType(scopedIn(p.def, &file, b), c.child(pascalCase(p.name)));
                    s.typeParamDefaults.push_back(def);
                }
                const std::shared_ptr<const Bindings> bound = d.typeParams.empty() ? nullptr : b;
                c.bindings = bound;
                s.fields = lowerFields(shapeOf(bound), d.name, c);
                addSchema(&file, std::move(s));
            }

            void lowerAliasDecl(const TsFile &file, const TsDecl &d, Ctx c)
            {
                if (!d.typeParams.empty())
                {
                    if (isTemplateAlias(d))
                        lowerStructDecl(file, d, [&](std::shared_ptr<const Bindings> b)
                                        { Ctx cc = c; cc.bindings = b; return objectShape(scopedIn(d.type, &file, b), cc); });
                    return; // other generic aliases are expanded where they're used
                }
                const TsTypePtr target = scopedIn(d.type, &file, nullptr);
                auto [u, uc] = unwrap(target, c);
                while (u->kind == TsType::Kind::Readonly ||
                       (u->kind == TsType::Kind::Ref && u->name == "Readonly" && u->args.size() == 1 && !resolveRef(u, uc)))
                {
                    TsTypePtr inner = scoped(u->args[0], uc);
                    std::tie(u, uc) = unwrap(inner, uc);
                }
                const bool isRecord = u->kind == TsType::Kind::Ref && u->name == "Record" && !resolveRef(u, uc);
                // `type B = A` (or an instance of a generic interface): a C++ alias.
                // A generic alias that expands per use (`Timestamped<X>`) is not.
                bool plainRef = false;
                if (u->kind == TsType::Kind::Ref)
                    if (const auto sym = resolveRef(u, uc); sym && sym->member.empty())
                        plainRef = sym->decl->kind != TsDecl::Kind::Alias || sym->decl->typeParams.empty() ||
                                   isTemplateAlias(*sym->decl);

                if (!plainRef && !isKeyword(u, "boolean"))
                    if (auto lits = literalSet(target, c, false))
                    {
                        if (std::all_of(lits->begin(), lits->end(), [](const Literal &l)
                                        { return l.kind == Literal::Kind::Boolean; }))
                        {
                            addAlias(file, d.name, makePrimitive("boolean"));
                            return;
                        }
                        // keeps the alias's own (already reserved) name
                        enumFromLiterals(*lits, d.name, typeText(d.type), c, true);
                        return;
                    }
                if (!plainRef && !isRecord && u->kind != TsType::Kind::Union && isObjectLike(target, c))
                {
                    ModelSchema s;
                    s.name = d.name;
                    s.cppKind = CppKind::Struct;
                    if (u->kind != TsType::Kind::Object)
                        s.origin = typeText(d.type);
                    s.fields = lowerFields(objectShape(target, c), d.name, c);
                    addSchema(&file, std::move(s));
                    return;
                }
                aliasStack_.insert(d.name);
                TypeRef r;
                try
                {
                    r = lowerType(target, c);
                }
                catch (...)
                {
                    aliasStack_.erase(d.name);
                    throw;
                }
                aliasStack_.erase(d.name);
                if (r.kind == TypeRef::Kind::Variant)
                    r.label = d.name;
                else if (r.kind == TypeRef::Kind::Optional && r.args[0].kind == TypeRef::Kind::Variant)
                    r.args[0].label = d.name + "Value"; // `type X = A | B | null`: X is the optional, XValue the union
                addAlias(file, d.name, std::move(r));
            }

            void addAlias(const TsFile &file, const std::string &name, TypeRef target)
            {
                ModelSchema a;
                a.name = name;
                a.cppKind = CppKind::Alias;
                a.aliasOf = std::move(target);
                addSchema(&file, std::move(a));
            }

            // --- recursion & ordering ----------------------------------------

            // Named types `t` needs to be complete (by-value positions);
            // std::vector allows an incomplete element type, Box breaks the need.
            void completeDeps(const TypeRef &t, bool complete, std::set<std::string> &out) const
            {
                switch (t.kind)
                {
                case TypeRef::Kind::Named:
                    if (complete)
                        out.insert(t.name);
                    for (const TypeRef &a : t.args)
                        completeDeps(a, complete, out);
                    return;
                case TypeRef::Kind::Array:
                    completeDeps(t.args[0], false, out);
                    return;
                case TypeRef::Kind::Box:
                    return;
                default:
                    for (const TypeRef &a : t.args)
                        completeDeps(a, complete, out);
                }
            }

            // Struct -> struct edges in this file, looking through aliases.
            std::map<std::string, std::set<std::string>> structGraph(const TsFile *f) const
            {
                std::map<std::string, std::set<std::string>> g;
                std::set<std::string> local;
                for (const ModelSchema *s : perFile_.at(f))
                    if (s->cppKind != CppKind::EnumClass)
                        local.insert(s->name);
                for (const ModelSchema *s : perFile_.at(f))
                {
                    std::set<std::string> deps;
                    if (s->cppKind == CppKind::Struct)
                        for (const FieldSchema &fs : s->fields)
                            completeDeps(fs.type, true, deps);
                    else if (s->cppKind == CppKind::Alias)
                        completeDeps(s->aliasOf, true, deps);
                    else
                        continue;
                    for (const std::string &d : deps)
                        if (local.count(d) != 0)
                            g[s->name].insert(d);
                    g[s->name];
                }
                return g;
            }

            static std::vector<std::set<std::string>> sccs(const std::map<std::string, std::set<std::string>> &g)
            {
                std::map<std::string, int> index, low;
                std::vector<std::string> stack;
                std::set<std::string> onStack;
                std::vector<std::set<std::string>> out;
                int counter = 0;
                std::function<void(const std::string &)> visit = [&](const std::string &v)
                {
                    index[v] = low[v] = counter++;
                    stack.push_back(v);
                    onStack.insert(v);
                    const auto it = g.find(v);
                    if (it != g.end())
                        for (const std::string &w : it->second)
                        {
                            if (index.count(w) == 0)
                            {
                                visit(w);
                                low[v] = std::min(low[v], low[w]);
                            }
                            else if (onStack.count(w) != 0)
                                low[v] = std::min(low[v], index[w]);
                        }
                    if (low[v] == index[v])
                    {
                        std::set<std::string> comp;
                        std::string w;
                        do
                        {
                            w = stack.back();
                            stack.pop_back();
                            onStack.erase(w);
                            comp.insert(w);
                        } while (w != v);
                        out.push_back(std::move(comp));
                    }
                };
                for (const auto &[v, _] : g)
                    if (index.count(v) == 0)
                        visit(v);
                return out;
            }

            void boxIn(TypeRef &t, bool complete, const std::set<std::string> &cycle) const
            {
                switch (t.kind)
                {
                case TypeRef::Kind::Named:
                    if (complete && cycle.count(t.name) != 0)
                    {
                        t = makeWrapper(TypeRef::Kind::Box, t);
                        return;
                    }
                    break;
                case TypeRef::Kind::Array:
                    boxIn(t.args[0], false, cycle);
                    return;
                case TypeRef::Kind::Box:
                    return;
                default:
                    break;
                }
                for (TypeRef &a : t.args)
                    boxIn(a, complete, cycle);
            }

            // A struct that (through other members) contains itself by value
            // can't exist in C++; those members become support::Box<T>.
            void boxRecursiveMembers(const TsFile *f)
            {
                if (perFile_.count(f) == 0)
                    return;
                const auto g = structGraph(f);
                for (const std::set<std::string> &comp : sccs(g))
                {
                    const std::string &any = *comp.begin();
                    const bool cyclic = comp.size() > 1 || g.at(any).count(any) != 0;
                    if (!cyclic)
                        continue;
                    for (ModelSchema *s : perFile_.at(f))
                        if (s->cppKind == CppKind::Struct && comp.count(s->name) != 0)
                            for (FieldSchema &field : s->fields)
                                boxIn(field.type, true, comp);
                }
            }

            // enums, then aliases (each after the aliases it names), then
            // structs (each after the structs it holds by value).
            std::vector<ModelSchema> ordered(const TsFile *f) const
            {
                std::vector<ModelSchema> out;
                if (perFile_.count(f) == 0)
                    return out;
                const std::vector<ModelSchema *> &mine = perFile_.at(f);
                for (const ModelSchema *s : mine)
                    if (s->cppKind == CppKind::EnumClass)
                        out.push_back(*s);

                std::map<std::string, const ModelSchema *> local;
                for (const ModelSchema *s : mine)
                    local[s->name] = s;
                std::set<std::string> done;
                std::function<void(const ModelSchema *, CppKind)> emit = [&](const ModelSchema *s, CppKind kind)
                {
                    if (!done.insert(s->name).second)
                        return;
                    std::set<std::string> deps;
                    if (kind == CppKind::Alias)
                        forEachType(s->aliasOf, [&](const TypeRef &r)
                                    { if (r.kind == TypeRef::Kind::Named) deps.insert(r.name); });
                    else
                        for (const FieldSchema &fs : s->fields)
                            completeDeps(fs.type, true, deps);
                    for (const std::string &d : deps)
                    {
                        const auto it = local.find(d);
                        if (it == local.end())
                            continue;
                        if (it->second->cppKind == kind)
                            emit(it->second, kind);
                        else if (kind == CppKind::Struct && it->second->cppKind == CppKind::Alias)
                        {
                            // a by-value alias member needs what the alias holds by value
                            std::set<std::string> through;
                            completeDeps(it->second->aliasOf, true, through);
                            for (const std::string &x : through)
                                if (const auto jt = local.find(x); jt != local.end() && jt->second->cppKind == CppKind::Struct)
                                    emit(jt->second, kind);
                        }
                    }
                    out.push_back(*s);
                };
                for (const ModelSchema *s : mine)
                    if (s->cppKind == CppKind::Alias)
                        emit(s, CppKind::Alias);
                for (const ModelSchema *s : mine)
                    if (s->cppKind == CppKind::Struct)
                        emit(s, CppKind::Struct);
                return out;
            }

            std::vector<std::string> includesOf(const TsFile *f, const std::vector<ModelSchema> &schemas,
                                                const std::vector<ModuleSchema> &modules) const
            {
                std::vector<std::string> out;
                auto note = [&](const TypeRef &r)
                {
                    if (r.kind != TypeRef::Kind::Named)
                        return;
                    const auto it = byName_.find(r.name);
                    if (it == byName_.end() || it->second.first == f)
                        return;
                    if (std::find(out.begin(), out.end(), it->second.first->path) == out.end())
                        out.push_back(it->second.first->path);
                };
                for (const ModelSchema &s : schemas)
                {
                    for (const FieldSchema &fs : s.fields)
                        forEachType(fs.type, note);
                    forEachType(s.aliasOf, note);
                    for (const auto &d : s.typeParamDefaults)
                        if (d)
                            forEachType(*d, note);
                }
                for (const ModuleSchema &m : modules)
                    for (const MethodSchema &method : m.methods)
                    {
                        for (const ParamSchema &p : method.params)
                        {
                            forEachType(p.type, note);
                            for (const TypeRef &a : p.callbackArgs)
                                forEachType(a, note);
                        }
                        if (method.returns)
                            forEachType(*method.returns, note);
                    }
                return out;
            }

            static void checkIncludeCycles(std::vector<LoweredFile> &files)
            {
                std::map<std::string, LoweredFile *> byPath;
                for (LoweredFile &f : files)
                    byPath[f.path] = &f;
                std::map<std::string, int> state; // 1 visiting, 2 done
                std::function<bool(const std::string &, std::vector<std::string> &)> visit =
                    [&](const std::string &p, std::vector<std::string> &trail) -> bool
                {
                    if (state[p] == 2)
                        return false;
                    if (state[p] == 1)
                    {
                        std::string cycle;
                        for (auto it = std::find(trail.begin(), trail.end(), p); it != trail.end(); ++it)
                            cycle += *it + " -> ";
                        byPath[p]->errors.push_back("circular type dependency between files: " + cycle + p +
                                                    " (move the shared types into one file)");
                        return true;
                    }
                    state[p] = 1;
                    trail.push_back(p);
                    bool found = false;
                    if (byPath.count(p) != 0)
                        for (const std::string &dep : byPath[p]->includes)
                            found = visit(dep, trail) || found;
                    trail.pop_back();
                    state[p] = 2;
                    return found;
                };
                for (LoweredFile &f : files)
                {
                    std::vector<std::string> trail;
                    visit(f.path, trail);
                }
            }
        };

    } // namespace

    std::vector<LoweredFile> lowerProgram(const std::vector<const ts::TsFile *> &files,
                                          const ModuleResolver &resolveModule)
    {
        return Lowerer(files, resolveModule).run();
    }

} // namespace codegen_cli
