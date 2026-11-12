// ===========================================================================
// Lowering: Object shapes (interfaces, object types, A & B, Partial/Pick/Omit, mapped
// types, T["k"]) and the fields lowered from them.
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{


    // --- object shapes -----------------------------------------------

    void Lowerer::mergeInto(Shape &base, const Shape &extra, bool override)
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


    Shape Lowerer::interfaceShape(const TsDecl &decl, const TsFile *file, std::shared_ptr<const Bindings> bindings)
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
    TsTypePtr Lowerer::dataBody(const TsDecl &decl)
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


    Shape Lowerer::objectShape(const TsTypePtr &t0, const Ctx &c0)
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


    Shape Lowerer::mappedShape(const TsTypePtr &t, const Ctx &c)
    {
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
            // `as X` renames the key (X evaluated with K bound): `never` drops it,
            // several literals split it. The value and `?` still come from K.
            std::vector<std::string> names{k.text};
            if (t->mappedHasAs && t->args.size() > 2)
            {
                const auto renamed = literalSet(scopedIn(t->args[2], c.file, b), c, true);
                if (!renamed)
                    fail("the 'as' clause of a mapped type must evaluate to string literals for key '" + k.text + "'");
                names.clear();
                for (const Literal &n : *renamed)
                    names.push_back(n.text);
            }
            for (const std::string &name : names)
            {
                for (const ShapeProp &p : shape.props)
                    if (p.name == name)
                        fail("the 'as' clause maps two keys to '" + name + "'");
                shape.props.push_back({name, optional, scopedIn(t->args[1], c.file, b)});
            }
        }
        return shape;
    }


    // T["a"], T["a" | "b"], T[number] -> the (scoped) property / element type.
    TsTypePtr Lowerer::indexedType(const TsTypePtr &t, const Ctx &c)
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


    bool Lowerer::isObjectLike(const TsTypePtr &t, const Ctx &c)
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


    std::string Lowerer::unsupportedMembersMessage(const TsTypePtr &t)
    {
        std::string list;
        for (const std::string &m : t->unsupportedMembers)
            list += (list.empty() ? "" : ", ") + m;
        return list + ": data models can't contain functions or signatures (callbacks belong in the TurboModule spec)";
    }


    std::vector<FieldSchema> Lowerer::lowerFields(const Shape &shape, const std::string &owner, const Ctx &c)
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
    void Lowerer::topNullish(const TsTypePtr &t0, const Ctx &c0, bool &hasNull, bool &hasUndefined)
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


    FieldSchema Lowerer::lowerField(const ShapeProp &p, const std::string &owner, const Ctx &c)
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


    TypeRef Lowerer::synthStruct(const Shape &shape, const std::string &base, const std::string &origin, const Ctx &c)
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

} // namespace ts_codegen::lowering
