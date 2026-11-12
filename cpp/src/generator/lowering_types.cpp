// ===========================================================================
// Lowering: TS type -> TypeRef: keywords, references, generics, Record keys, and
// unions (enums from literal unions, std::variant otherwise).
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{


    TypeRef Lowerer::lowerKey(const TsTypePtr &t0, const Ctx &c0)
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


    TypeRef Lowerer::lowerType(const TsTypePtr &t0, const Ctx &c0)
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


    TypeRef Lowerer::lowerUncached(const TsTypePtr &t, const Ctx &c)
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
            // [A, B?] -> Tuple<A, Opt<B>>: B may be missing (or null) at the end.
            // [A, ...B[]] -> Tuple<A, Rest<B>>: the rest of the array.
            TypeRef tuple{TypeRef::Kind::Tuple, "", {}, {}};
            bool sawOptional = false;
            for (std::size_t i = 0; i < t->args.size(); ++i)
            {
                const int flag = t->tupleFlags[i];
                TypeRef element = lowerType(scoped(t->args[i], c), c.child("Item" + std::to_string(i)));
                if (flag == 2)
                {
                    if (i + 1 != t->args.size())
                        fail("a rest element ('...') must be the last element of a tuple");
                    if (element.kind != TypeRef::Kind::Array)
                        fail("a rest element ('...') must be an array type, like ...string[]");
                    element = makeWrapper(TypeRef::Kind::RestElement, element.args[0]);
                }
                else if (flag == 1)
                {
                    sawOptional = true;
                    if (element.kind == TypeRef::Kind::Optional) // [A, (B | null)?]: absent and null are the same here
                        element = element.args[0];
                    element = makeWrapper(TypeRef::Kind::OptionalElement, std::move(element));
                }
                else if (sawOptional)
                    fail("a required tuple element can't follow an optional one");
                tuple.args.push_back(std::move(element));
            }
            return tuple;
        }
        case TsType::Kind::Union:
            return lowerUnion(t, c);
        case TsType::Kind::Intersection:
        {
            // Branded primitive: `string & { __brand: "UserId" }` is a string on the wire.
            // Two brands are integers: `number & { __brand: "int32" }` (-2^31..2^31-1)
            // and "int64" (limited to +-2^53-1, what a JS number holds exactly).
            std::optional<std::string> primitive;
            std::optional<std::string> integer;
            bool restAreObjects = true;
            for (const TsTypePtr &m : t->args)
            {
                auto [u, uc] = unwrap(scoped(m, c), c);
                if (u->kind == TsType::Kind::Keyword && (u->name == "string" || u->name == "number" || u->name == "boolean"))
                    primitive = u->name;
                else if (u->kind != TsType::Kind::Object)
                    restAreObjects = false;
                else
                    for (const TsProp &p : u->props)
                        if (p.name == "__brand")
                            if (auto [b, bc] = unwrap(scoped(p.type, uc), uc);
                                b->kind == TsType::Kind::Literal && b->literal.kind == Literal::Kind::String &&
                                (b->literal.text == "int32" || b->literal.text == "int64"))
                                integer = b->literal.text;
            }
            if (primitive && restAreObjects)
            {
                if (integer && *primitive == "number")
                    return makePrimitive(*integer);
                return makePrimitive(*primitive);
            }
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


    TypeRef Lowerer::lowerKeyword(const std::string &k)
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


    TypeRef Lowerer::lowerRef(const TsTypePtr &t, const Ctx &c)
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


    bool Lowerer::isTemplateAlias(const TsDecl &d)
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


    TypeRef Lowerer::namedInstance(const TsDecl &d, const TsFile &declFile, const std::vector<TsTypePtr> &args, const Ctx &c)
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

    void Lowerer::collectUnion(const TsTypePtr &t0, const Ctx &c0, bool deep, std::vector<TsTypePtr> &out,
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


    bool Lowerer::isNamedAliasRef(const TsTypePtr &t, const Ctx &c)
    {
        if (t->kind != TsType::Kind::Ref)
            return false;
        const auto sym = resolveRef(t, c);
        return sym && sym->member.empty() &&
               ((sym->decl->kind == TsDecl::Kind::Alias && sym->decl->typeParams.empty()) ||
                sym->decl->kind == TsDecl::Kind::Enum);
    }


    TypeRef Lowerer::lowerUnion(const TsTypePtr &t, const Ctx &c)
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
    void Lowerer::checkVariants()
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

} // namespace ts_codegen::lowering
