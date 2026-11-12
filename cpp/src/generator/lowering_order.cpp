// ===========================================================================
// Lowering: After lowering: Box<T> for recursive members, emit order, #includes, and
// include cycles between files.
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{


    // --- recursion & ordering ----------------------------------------

    // Named types `t` needs to be complete (by-value positions);
    // std::vector allows an incomplete element type, Box breaks the need.
    void Lowerer::completeDeps(const TypeRef &t, bool complete, std::set<std::string> &out) const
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
        case TypeRef::Kind::RestElement: // support::Rest is a std::vector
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
    std::map<std::string, std::set<std::string>> Lowerer::structGraph(const TsFile *f) const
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


    std::vector<std::set<std::string>> Lowerer::sccs(const std::map<std::string, std::set<std::string>> &g)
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


    void Lowerer::boxIn(TypeRef &t, bool complete, const std::set<std::string> &cycle) const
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
        case TypeRef::Kind::RestElement:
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
    void Lowerer::boxRecursiveMembers(const TsFile *f)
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
    std::vector<ModelSchema> Lowerer::ordered(const TsFile *f) const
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


    std::vector<std::string> Lowerer::includesOf(const TsFile *f, const std::vector<ModelSchema> &schemas,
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


    void Lowerer::checkIncludeCycles(std::vector<LoweredFile> &files)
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

} // namespace ts_codegen::lowering
