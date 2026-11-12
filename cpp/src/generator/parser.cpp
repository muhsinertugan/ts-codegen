// ===========================================================================
// Parser entry points: load a program (entry files + their relative imports),
// parse each file (ts_parser.cpp) and lower it (lowering.cpp).
// ===========================================================================
#include "generator/parser.hpp"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <map>

#include "lowering.hpp"
#include "ts_ast.hpp"

namespace codegen_cli
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string normalize(const std::string &path)
        {
            return fs::path(path).lexically_normal().generic_string();
        }

        bool isRelative(const std::string &spec)
        {
            return spec.rfind("./", 0) == 0 || spec.rfind("../", 0) == 0 || spec == "." || spec == "..";
        }

        std::vector<std::string> candidates(const std::string &fromPath, const std::string &spec)
        {
            const fs::path base = fs::path(fromPath).parent_path() / spec;
            std::string b = normalize(base.generic_string());
            std::vector<std::string> out;
            for (const char *ext : {".js", ".jsx", ".mjs"})
                if (b.size() > std::string(ext).size() && b.compare(b.size() - std::string(ext).size(), std::string::npos, ext) == 0)
                {
                    const std::string stem = b.substr(0, b.size() - std::string(ext).size());
                    out.push_back(stem + ".ts");
                    out.push_back(stem + ".tsx");
                }
            if (fs::path(b).extension() == ".ts" || fs::path(b).extension() == ".tsx")
                out.push_back(b);
            for (const char *ext : {".ts", ".tsx", ".d.ts"})
                out.push_back(b + ext);
            out.push_back(normalize(b + "/index.ts"));
            out.push_back(normalize(b + "/index.tsx"));
            return out;
        }

    } // namespace

    std::vector<ProgramFile> parseProgram(const std::vector<std::string> &entries, const FileReader &read)
    {
        std::deque<ts::TsFile> files; // stable addresses
        std::map<std::string, ts::TsFile *> byPath;
        std::map<std::pair<const ts::TsFile *, std::string>, ModuleRef> modules;
        std::deque<std::string> queue;
        std::vector<std::string> unreadable;

        auto load = [&](const std::string &path) -> ts::TsFile *
        {
            const auto it = byPath.find(path);
            if (it != byPath.end())
                return it->second;
            const std::optional<std::string> source = read(path);
            if (!source)
                return nullptr;
            files.push_back(ts::parseFile(path, *source));
            byPath[path] = &files.back();
            queue.push_back(path);
            return &files.back();
        };

        for (const std::string &entry : entries)
            if (load(normalize(entry)) == nullptr)
                unreadable.push_back(entry);

        while (!queue.empty())
        {
            ts::TsFile *file = byPath[queue.front()];
            queue.pop_front();
            std::vector<std::string> specs;
            for (const ts::TsImport &imp : file->imports)
                specs.push_back(imp.from);
            for (const ts::TsExport &exp : file->exports)
                if (!exp.from.empty())
                    specs.push_back(exp.from);
            for (const std::string &spec : specs)
            {
                const auto key = std::make_pair(static_cast<const ts::TsFile *>(file), spec);
                if (modules.count(key) != 0)
                    continue;
                ModuleRef ref;
                if (!isRelative(spec))
                    ref.external = true;
                else
                {
                    for (const std::string &candidate : candidates(file->path, spec))
                        if ((ref.file = load(candidate)) != nullptr)
                            break;
                    if (ref.file == nullptr)
                        file->errors.push_back("cannot find module '" + spec + "'");
                }
                modules[key] = ref;
            }
        }

        std::vector<const ts::TsFile *> ordered;
        for (const ts::TsFile &f : files)
            ordered.push_back(&f);
        const ModuleResolver resolve = [&](const ts::TsFile &from, const std::string &spec)
        {
            const auto it = modules.find({&from, spec});
            return it == modules.end() ? ModuleRef{} : it->second;
        };

        std::map<std::string, std::vector<std::string>> importsOf;
        for (const auto &[key, ref] : modules)
            if (ref.file != nullptr)
            {
                std::vector<std::string> &list = importsOf[key.first->path];
                if (std::find(list.begin(), list.end(), ref.file->path) == list.end())
                    list.push_back(ref.file->path);
            }

        std::vector<ProgramFile> out;
        for (LoweredFile &lf : lowerProgram(ordered, resolve))
            out.push_back({lf.path, {std::move(lf.schemas), std::move(lf.errors), std::move(lf.includes), std::move(lf.modules),
                                     importsOf[lf.path]}});
        for (const std::string &path : unreadable)
            out.push_back({path, {{}, {"cannot read " + path}, {}, {}, {}}});
        return out;
    }

    ParseResult parseModelsChecked(const std::string &source)
    {
        const std::string path = "input.ts";
        std::vector<ProgramFile> files = parseProgram({path}, [&](const std::string &p) -> std::optional<std::string>
                                                      {
                                                          if (p == path)
                                                              return source;
                                                          return std::nullopt; });
        return std::move(files.front().result);
    }

    std::vector<ModelSchema> parseModels(const std::string &source)
    {
        return parseModelsChecked(source).schemas;
    }

} // namespace codegen_cli
