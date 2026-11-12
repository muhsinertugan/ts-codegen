// ===========================================================================
// Lowering: Imports, exports and names; scoping types to their file and generic bindings.
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{


    // --- name resolution -------------------------------------------

    const TsFile *Lowerer::module(const TsFile &from, const std::string &spec, std::string *external) const
    {
        const ModuleRef m = resolveModule_(from, spec);
        if (m.external && external)
            *external = spec;
        return m.file;
    }


    std::optional<Sym> Lowerer::resolveExport(const TsFile &file, const std::string &name, int depth) const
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
    std::optional<Sym> Lowerer::resolveName(const TsFile &file, const std::string &qualified, std::string *external) const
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


    std::optional<Sym> Lowerer::resolveRef(const TsTypePtr &ref, const Ctx &c, std::string *external) const
    {
        return resolveName(*c.file, ref->name, external);
    }


    // --- scoping -----------------------------------------------------

    TsTypePtr Lowerer::scoped(const TsTypePtr &t, const Ctx &c)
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


    TsTypePtr Lowerer::scopedIn(const TsTypePtr &t, const TsFile *file, std::shared_ptr<const Bindings> bindings)
    {
        TsType s;
        s.kind = TsType::Kind::Scoped;
        s.args = {t};
        s.scope = file;
        s.bindings = std::move(bindings);
        return makeType(std::move(s));
    }


    // Strips Scoped wrappers and resolves bound type parameters.
    std::pair<TsTypePtr, Ctx> Lowerer::unwrap(TsTypePtr t, Ctx c)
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


    std::shared_ptr<const Bindings> Lowerer::bindingsFor(const TsDecl &decl, const TsFile &declFile,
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


    const TsDecl *Lowerer::constDecl(const TsTypePtr &query, const Ctx &c, const TsFile **file) const
    {
        const auto sym = resolveName(*c.file, query->name, nullptr);
        if (!sym || sym->decl->kind != TsDecl::Kind::Const)
            return nullptr;
        if (file)
            *file = sym->file;
        return sym->decl;
    }

} // namespace ts_codegen::lowering
