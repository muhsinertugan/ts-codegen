// ===========================================================================
// Lowering: TurboModule specs (`interface Spec extends TurboModule`) -> ModuleSchema.
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{


    // --- TurboModule specs --------------------------------------------

    bool Lowerer::extendsTurboModule(const TsDecl &d)
    {
        return std::any_of(d.extends.begin(), d.extends.end(), [](const TsTypePtr &e)
                           { return e->kind == TsType::Kind::Ref && e->name == "TurboModule"; });
    }


    std::string Lowerer::fileStem(const std::string &path)
    {
        return stripTsExtension(path.substr(path.find_last_of('/') + 1));
    }


    // The non-null part of `T | null | undefined` (nullptr if there's
    // more than one), and whether null/undefined was in it.
    TsTypePtr Lowerer::withoutNullish(const TsTypePtr &t, const Ctx &c, bool &nullable)
    {
        std::vector<TsTypePtr> rest;
        bool hasNull = false;
        bool hasUndefined = false;
        collectUnion(t, c, false, rest, hasNull, hasUndefined);
        nullable = hasNull || hasUndefined;
        return rest.size() == 1 ? rest[0] : nullptr;
    }


    void Lowerer::lowerModule(const TsFile &file, const TsDecl &d)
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
            // `CodegenTypes.EventEmitter<T>` (or EventEmitter imported from React
            // Native's CodegenTypes): an event, not a method
            if (p.type->kind == TsType::Kind::Ref && p.type->args.size() == 1 &&
                (p.type->name == "CodegenTypes.EventEmitter" || p.type->name == "EventEmitter"))
            {
                Ctx c;
                c.file = &file;
                c.owner = &file;
                c.where = label + "." + p.name;
                c.name = base + pascalCase(p.name);
                try
                {
                    m.events.push_back(lowerEvent(p, c));
                }
                catch (const LowerError &e)
                {
                    error(&file, c.where + ": " + e.what());
                }
                continue;
            }
            auto [u, uc] = unwrap(scopedIn(p.type, &file, nullptr), Ctx{});
            if (u->kind == TsType::Kind::Function)
                members.push_back({p.name, p.optional, u, p.doc});
            else
                error(&file, label + "." + p.name + ": a TurboModule spec may only contain methods and events (CodegenTypes.EventEmitter<T>)");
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


    EventSchema Lowerer::lowerEvent(const TsProp &member, const Ctx &c)
    {
        if (member.optional)
            fail("an event can't be optional");
        EventSchema event;
        event.name = member.name;
        auto [payload, pc] = unwrap(scopedIn(member.type->args[0], c.file, nullptr), c);
        if (isKeyword(payload, "void") || isKeyword(payload, "undefined"))
            return event;
        event.payload = lowerType(scopedIn(member.type->args[0], c.file, nullptr), c);
        if (event.payload->kind == TypeRef::Kind::Optional)
            fail("an event's value can't be null or undefined (React Native's rule); send an object with an optional field instead");
        return event;
    }


    MethodSchema Lowerer::lowerMethod(const TsProp &member, const Ctx &c)
    {
        const TsTypePtr &f = member.type;
        if (f->name.find("generic") != std::string::npos)
            fail("generic methods aren't supported");
        if (f->args.empty())
            fail("needs a return type");
        MethodSchema method;
        method.name = member.name;
        method.optional = member.optional;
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
                return method; // Promise<void>: resolves without a value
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
    void Lowerer::checkModules()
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
        for (const auto &entry : modules_)
            for (const ModuleSchema &m : entry.second)
                for (const EventSchema &e : m.events)
                    if (e.payload && looseSpecType(*e.payload, lk).empty())
                        error(entry.first, m.name + "." + e.name + ": the event's value ('" + typeToCpp(*e.payload) +
                                               "') can be more than one kind of JS value; React Native's generated spec "
                                               "can't pass that through — wrap it in an object");
    }

} // namespace ts_codegen::lowering
