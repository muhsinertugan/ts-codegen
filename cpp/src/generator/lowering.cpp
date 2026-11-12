// ===========================================================================
// Lowering: lowerProgram, Lowerer::run and the schema bookkeeping (names, lookup).
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{


    std::vector<LoweredFile> Lowerer::run()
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


    const ModelSchema *Lowerer::lookup(const std::string &name) const
    {
        const auto it = byName_.find(name);
        return it == byName_.end() ? nullptr : it->second.second;
    }

    SchemaLookup Lowerer::lookupFn() const
    {
        return [this](const std::string &n)
        { return lookup(n); };
    }


    void Lowerer::addSchema(const TsFile *owner, ModelSchema s)
    {
        all_.push_back(std::move(s));
        ModelSchema *p = &all_.back();
        byName_[p->name] = {owner, p};
        perFile_[owner].push_back(p);
    }


    std::string Lowerer::uniqueName(const std::string &base, const TsFile *owner)
    {
        std::string name = cppIdentifier(base.empty() ? "Anonymous" : base);
        for (int i = 2; taken_.count(name) != 0; ++i)
            name = cppIdentifier(base) + std::to_string(i);
        taken_[name] = owner;
        return name;
    }


    void Lowerer::registerDeclNames()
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

} // namespace ts_codegen::lowering

namespace ts_codegen
{

    std::vector<LoweredFile> lowerProgram(const std::vector<const ts::TsFile *> &files,
                                          const ModuleResolver &resolveModule)
    {
        return lowering::Lowerer(files, resolveModule).run();
    }

} // namespace ts_codegen
