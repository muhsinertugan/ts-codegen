// ===========================================================================
// Lowering: Top-level declarations: interfaces, type aliases, enums.
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{


    // --- declarations ------------------------------------------------

    void Lowerer::lowerDecl(const TsFile &file, const TsDecl &d)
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
    void Lowerer::lowerStructDecl(const TsFile &file, const TsDecl &d, ShapeFn shapeOf)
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


    void Lowerer::lowerAliasDecl(const TsFile &file, const TsDecl &d, Ctx c)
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


    void Lowerer::addAlias(const TsFile &file, const std::string &name, TypeRef target)
    {
        ModelSchema a;
        a.name = name;
        a.cppKind = CppKind::Alias;
        a.aliasOf = std::move(target);
        addSchema(&file, std::move(a));
    }

} // namespace ts_codegen::lowering
