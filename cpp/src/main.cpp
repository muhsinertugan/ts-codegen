// ===========================================================================
// Phase 3 — generator CLI. Parses TS model files and writes C++ headers:
// <model>.hpp (structs/enums + JSON) and, since Phase D, <model>.bridging.hpp
// (React Native JSI Bridging<T> for the same types).
//
//   ./codegen_cli                          # regenerate every model in ts/src/models
//   ./codegen_cli --out DIR a.ts b.ts      # custom inputs / output directory
//   ./codegen_cli --help                   # every option (kUsage below)
//
// TurboModule specs (Phase F) and Kotlin / Swift output (platform
// TurboModules) are driven by the --rn-* / --kotlin-* / --swift-* options.
//
// The build runs this automatically into build/generated/models/ (the only
// copy of the model headers); the default cpp/generated/ is for manual runs.
// ===========================================================================
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "generator/bridging_emitter.hpp"
#include "generator/emitter.hpp"
#include "generator/module_emitter.hpp"
#include "generator/platform_emitters.hpp"
#include "generator/parser.hpp"
#include "generator/source_stamp.hpp"

namespace fs = std::filesystem;

#ifndef CODEGEN_REPO_ROOT
#define CODEGEN_REPO_ROOT "."
#endif

namespace
{

    std::optional<std::string> readFile(const std::string &path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return std::nullopt;
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    // Leaves an unchanged file untouched, so its timestamp doesn't trigger rebuilds.
    void writeIfChanged(const fs::path &path, const std::string &content)
    {
        if (const std::optional<std::string> old = readFile(path.string()); old && *old == content)
            return;
        std::ofstream(path, std::ios::binary) << content;
    }

    // user-profile.ts -> user_profile (.hpp / .bridging.hpp)
    std::string headerStem(const fs::path &tsFile)
    {
        std::string stem = tsFile.filename().string();
        for (const char *ext : {".d.ts", ".tsx", ".ts"})
            if (stem.size() > std::string(ext).size() &&
                stem.compare(stem.size() - std::string(ext).size(), std::string::npos, ext) == 0)
            {
                stem.resize(stem.size() - std::string(ext).size());
                break;
            }
        std::replace(stem.begin(), stem.end(), '-', '_');
        std::replace(stem.begin(), stem.end(), '.', '_');
        return stem;
    }

    // How a path is shown in messages (and in the generated files' "generated
    // from" comment): relative to the repo, else to the working directory (an
    // app), else as given — never a long "../../.." climb out of either.
    std::string displayPath(const fs::path &path, const fs::path &repoRoot)
    {
        std::error_code ec;
        for (const fs::path &base : {repoRoot, fs::current_path(ec)})
        {
            if (base.empty())
                continue;
            const fs::path rel = fs::relative(path, base, ec);
            if (!ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
                return rel.generic_string();
        }
        return path.lexically_normal().generic_string();
    }

    bool isRepoRoot(const fs::path &dir)
    {
        std::error_code ec;
        return fs::is_directory(dir / "ts" / "src" / "models", ec) &&
               fs::is_regular_file(dir / "cpp" / "src" / "generator" / "emitter.cpp", ec);
    }

    // This repo's root, which supplies the default inputs (ts/src/models) and
    // output (cpp/generated/models). Tried in order: --root, $CODEGEN_REPO_ROOT,
    // the checkout this binary was built from (if it's still there), then the
    // working directory and its parents. Empty if none of them is the repo.
    fs::path findRepoRoot(const fs::path &explicitRoot)
    {
        if (!explicitRoot.empty())
            return explicitRoot;
        if (const char *env = std::getenv("CODEGEN_REPO_ROOT"); env && *env)
            return env;
        if (isRepoRoot(CODEGEN_REPO_ROOT))
            return CODEGEN_REPO_ROOT;
        std::error_code ec;
        for (fs::path dir = fs::current_path(ec); !ec && !dir.empty(); dir = dir.parent_path())
        {
            if (isRepoRoot(dir))
                return dir;
            if (dir == dir.parent_path())
                break;
        }
        return {};
    }

    constexpr const char *kUsage =
        R"(usage: codegen_cli [options] [file.ts ...]

Generates C++ model headers (<model>.hpp, <model>.bridging.hpp) from TypeScript
models. With no files, regenerates every model in <repo>/ts/src/models.
Files the inputs import (relative imports) are generated too.

options:
  --out DIR                 C++ model headers (default: <repo>/cpp/generated/models)
  --root DIR                the repo root, for the defaults above. Otherwise:
                            $CODEGEN_REPO_ROOT, the checkout this binary was
                            built from, or the working directory or a parent.
                            Not needed when you pass files and --out.

TurboModule specs (inputs declaring `interface Spec extends TurboModule`):
  --rn-spec-out DIR         loose spec for React Native's codegen (Native<X>.ts)
  --rn-wrapper-out DIR      typed module for app code (<X>.ts)
  --rn-native-out DIR       C++ base class, iOS provider, Android registry
                            (default: the --out directory)
  --rn-spec-header NAME     RN codegen's header for the app's specs (default: AppSpecsJSI.h)
  --rn-platform-module NAME this spec is implemented in Kotlin/Swift, not C++ (repeatable)

Kotlin / Swift:
  --kotlin-out DIR          Kotlin models + runtime (needs --kotlin-package)
  --kotlin-package PKG      package for the generated Kotlin
  --swift-out DIR           Swift models + runtime
  --swift-prefix P          prefix for generated Swift file names

  -h, --help                show this help

exit status: 0 on success, 1 if any file failed, 2 on bad usage
)";

} // namespace

int main(int argc, char **argv)
{
    fs::path rootArg, outDir, specOut, wrapperOut, nativeOut;
    std::string rnSpecHeader = "AppSpecsJSI.h";
    fs::path kotlinOut, swiftOut;
    codegen_cli::KotlinOptions kotlin;
    codegen_cli::SwiftOptions swift;
    std::vector<std::string> platformModules;
    std::vector<std::string> inputs;

    const auto usageError = [](const std::string &message)
    {
        std::cerr << "codegen_cli: " << message << "\n(run codegen_cli --help for usage)\n";
        return 2;
    };
    bool onlyFiles = false; // after "--", everything is a file
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (onlyFiles || arg.empty() || arg[0] != '-')
        {
            inputs.push_back(arg);
            continue;
        }
        if (arg == "--")
        {
            onlyFiles = true;
            continue;
        }
        if (arg == "-h" || arg == "--help")
        {
            std::cout << kUsage;
            return 0;
        }
        // every other option takes a value
        std::string *stringValue = nullptr;
        fs::path *pathValue = nullptr;
        if (arg == "--out")
            pathValue = &outDir;
        else if (arg == "--root")
            pathValue = &rootArg;
        else if (arg == "--rn-spec-out")
            pathValue = &specOut;
        else if (arg == "--rn-wrapper-out")
            pathValue = &wrapperOut;
        else if (arg == "--rn-native-out")
            pathValue = &nativeOut;
        else if (arg == "--rn-spec-header")
            stringValue = &rnSpecHeader;
        else if (arg == "--kotlin-out")
            pathValue = &kotlinOut;
        else if (arg == "--kotlin-package")
            stringValue = &kotlin.package;
        else if (arg == "--swift-out")
            pathValue = &swiftOut;
        else if (arg == "--swift-prefix")
            stringValue = &swift.prefix;
        else if (arg != "--rn-platform-module")
            return usageError("unknown option " + arg);
        if (i + 1 >= argc)
            return usageError(arg + " needs a value");
        const std::string value = argv[++i];
        if (pathValue)
            *pathValue = value;
        else if (stringValue)
            *stringValue = value;
        else
            platformModules.push_back(value);
    }

    // The repo root is only needed for the defaults: no files, or no --out.
    const fs::path repoRoot = findRepoRoot(rootArg);
    const bool needsRoot = inputs.empty() || outDir.empty();
    if (needsRoot && repoRoot.empty())
        return usageError(std::string("can't find the repo root (ts/src/models) for the default ") +
                          (inputs.empty() ? "input files" : "--out") +
                          "; pass --root DIR or set CODEGEN_REPO_ROOT" +
                          (inputs.empty() ? ", or pass the .ts files" : ", or pass --out DIR"));
    const fs::path modelsDir = repoRoot / "ts" / "src" / "models";
    if (inputs.empty() && !fs::is_directory(modelsDir))
        return usageError("no input files, and " + modelsDir.string() + " is not a directory");
    if (outDir.empty())
        outDir = repoRoot / "cpp" / "generated" / "models";
    if (nativeOut.empty())
        nativeOut = outDir;
    if (inputs.empty())
    {
        // Every model file in the folder, minus the contract helpers that live
        // beside them (they declare TS-side schema types, not models).
        const std::vector<std::string> notModels = {"index.ts", "model-schemas.ts", "supported-subset.ts"};
        for (const fs::directory_entry &entry : fs::directory_iterator(modelsDir))
        {
            const fs::path &p = entry.path();
            const std::string name = p.filename().string();
            if (p.extension() == ".ts" &&
                std::find(notModels.begin(), notModels.end(), name) == notModels.end())
                inputs.push_back(p.string());
        }
        std::sort(inputs.begin(), inputs.end());
    }

    std::error_code ec;
    if (!kotlinOut.empty() && kotlin.package.empty())
    {
        return usageError("--kotlin-out needs --kotlin-package");
    }
    for (const fs::path &dir : {outDir, specOut, wrapperOut, nativeOut, kotlinOut, swiftOut})
    {
        if (dir.empty())
            continue;
        fs::create_directories(dir, ec);
        if (ec)
        {
            std::cerr << "cannot create " << dir << ": " << ec.message() << '\n';
            return 1;
        }
    }

    const std::vector<codegen_cli::ProgramFile> program = codegen_cli::parseProgram(inputs, readFile);

    // Source checksums (Phase 6): a file's stamp hashes it plus everything it
    // imports, transitively — imports in sorted order after the file itself.
    std::map<std::string, const codegen_cli::ProgramFile *> byPath;
    for (const codegen_cli::ProgramFile &file : program)
        byPath[file.path] = &file;
    const auto stampFor = [&](const codegen_cli::ProgramFile &entry)
    {
        std::vector<std::string> seen = {entry.path};
        for (std::size_t i = 0; i < seen.size(); ++i)
            if (const auto it = byPath.find(seen[i]); it != byPath.end())
                for (const std::string &dep : it->second->result.imports)
                    if (std::find(seen.begin(), seen.end(), dep) == seen.end())
                        seen.push_back(dep);
        std::sort(seen.begin() + 1, seen.end());
        std::vector<codegen_cli::StampSource> sources;
        for (const std::string &path : seen)
            sources.push_back({displayPath(path, repoRoot), readFile(path).value_or("")});
        return codegen_cli::stampLine(sources);
    };

    // Types from every file, so a header can see the ones it imports.
    std::map<std::string, const codegen_cli::ModelSchema *> allTypes;
    for (const codegen_cli::ProgramFile &file : program)
        for (const codegen_cli::ModelSchema &s : file.result.schemas)
            allTypes[s.name] = &s;
    codegen_cli::HeaderContext context;
    context.lookup = [&allTypes](const std::string &name) -> const codegen_cli::ModelSchema *
    {
        const auto it = allTypes.find(name);
        return it == allTypes.end() ? nullptr : it->second;
    };

    std::map<std::string, std::string> stemOwner;
    std::vector<codegen_cli::ModuleSchema> modules;
    int failures = 0;
    for (const codegen_cli::ProgramFile &file : program)
    {
        const std::string relStr = displayPath(file.path, repoRoot);
        const bool isEntry = std::find_if(inputs.begin(), inputs.end(), [&](const std::string &in)
                                          { return fs::path(in).lexically_normal() == fs::path(file.path).lexically_normal(); }) != inputs.end();
        std::vector<std::string> errors = file.result.errors;
        const std::string stem = headerStem(file.path);
        if (const auto [it, inserted] = stemOwner.emplace(stem, relStr); !inserted)
            errors.push_back("generates " + stem + ".hpp, like " + it->second + " (rename one of the files)");
        if (!file.result.modules.empty() && (specOut.empty() || wrapperOut.empty()))
            errors.push_back("declares a TurboModule spec: pass --rn-spec-out and --rn-wrapper-out");
        if (errors.empty() && file.result.schemas.empty() && file.result.modules.empty())
        {
            if (isEntry)
                errors.push_back("no supported models");
            else
                continue; // e.g. an index.ts that only re-exports
        }
        if (!errors.empty())
        {
            // Refuse to write a header we know is wrong or won't compile.
            for (const std::string &error : errors)
                std::cerr << relStr << ": error: " << error << '\n';
            ++failures;
            continue;
        }

        const std::string stamp = stampFor(file);
        const auto write = [&stamp](const fs::path &path, const std::string &content)
        { writeIfChanged(path, codegen_cli::insertStamp(content, stamp)); };

        context.includes.clear();
        for (const std::string &dep : file.result.includes)
            context.includes.push_back(headerStem(dep) + ".hpp");
        const std::string modelHeader = stem + ".hpp";
        if (!file.result.schemas.empty())
        {
            const fs::path outPath = outDir / modelHeader;
            write(outPath, codegen_cli::generateHeader(file.result.schemas, relStr, context));
            write(outDir / (stem + ".bridging.hpp"), codegen_cli::generateBridgingHeader(file.result.schemas, modelHeader, relStr, context));
            std::cout << "generated " << displayPath(outPath, repoRoot) << " from " << relStr << " ("
                      << file.result.schemas.size() << " types)\n";
            const std::string platformStem = codegen_cli::platformFileStem(file.path);
            if (!kotlinOut.empty())
                write(kotlinOut / (platformStem + ".kt"),
                               codegen_cli::generateKotlinModels(file.result.schemas, context.lookup, kotlin, relStr));
            if (!swiftOut.empty())
                write(swiftOut / (swift.prefix + platformStem + ".swift"),
                               codegen_cli::generateSwiftModels(file.result.schemas, context.lookup, swift, relStr));
        }

        for (const codegen_cli::ModuleSchema &module : file.result.modules)
        {
            // the bridging headers this module's types need (its own file's first)
            std::vector<std::string> bridging;
            if (!file.result.schemas.empty())
                bridging.push_back(stem + ".bridging.hpp");
            for (const std::string &dep : file.result.includes)
                bridging.push_back(headerStem(dep) + ".bridging.hpp");
            const std::string name = codegen_cli::moduleBaseName(module);
            auto importPath = [](const fs::path &from, const fs::path &to)
            {
                std::string rel = fs::relative(to, fs::absolute(from).lexically_normal()).generic_string();
                for (const char *ext : {".tsx", ".ts"})
                    if (rel.size() > std::string(ext).size() && rel.compare(rel.size() - std::string(ext).size(), std::string::npos, ext) == 0)
                        rel.resize(rel.size() - std::string(ext).size());
                return rel.rfind("../", 0) == 0 ? rel : "./" + rel;
            };
            const fs::path wrapperDir = fs::absolute(wrapperOut).lexically_normal();
            write(specOut / (module.name + ".ts"), codegen_cli::generateLooseSpecTs(module, context.lookup, relStr));
            write(wrapperOut / (name + ".ts"), codegen_cli::generateTypedWrapperTs(module, importPath(wrapperDir, fs::absolute(specOut / module.name)),
                                                       importPath(wrapperDir, fs::absolute(file.path)), relStr));
            const bool platform = std::find(platformModules.begin(), platformModules.end(), module.name) != platformModules.end();
            if (platform)
            {
                // Kotlin / Swift module: typed adapters instead of a C++ base class
                if (!kotlinOut.empty())
                    write(kotlinOut / (module.name + "Typed.kt"),
                                   codegen_cli::generateKotlinModule(module, context.lookup, kotlin, relStr));
                if (!swiftOut.empty())
                    write(swiftOut / (swift.prefix + module.name + "Typed.swift"),
                                   codegen_cli::generateSwiftModule(module, context.lookup, swift, relStr));
                if (kotlinOut.empty() && swiftOut.empty())
                    std::cerr << relStr << ": warning: " << module.name
                              << " is a platform module but neither --kotlin-out nor --swift-out is set\n";
            }
            else
            {
                write(nativeOut / (module.name + ".typed.h"), codegen_cli::generateTypedModuleBase(module, rnSpecHeader, bridging, relStr));
                write(nativeOut / (module.name + "Provider.mm"), codegen_cli::generateModuleProviderMm(module));
                modules.push_back(module);
            }
            std::cout << "generated " << (platform ? "platform " : "") << "TurboModule " << module.name << " from " << relStr
                      << " (" << module.methods.size() << " methods)\n";
        }
    }
    if (!modules.empty() && failures == 0)
        writeIfChanged(nativeOut / "typed_modules.h", codegen_cli::generateModuleRegistry(modules));
    if (!kotlinOut.empty() && failures == 0)
    {
        writeIfChanged(kotlinOut / "TypedNative.kt", codegen_cli::generateKotlinRuntime(kotlin));
        writeIfChanged(kotlinOut / "TypedNativeRN.kt", codegen_cli::generateKotlinRnRuntime(kotlin));
    }
    if (!swiftOut.empty() && failures == 0)
        writeIfChanged(swiftOut / (swift.prefix + "TypedNative.swift"), codegen_cli::generateSwiftRuntime(swift));
    if (failures != 0)
        std::cerr << failures << " file(s) failed; no header written for them\n";
    return failures == 0 ? 0 : 1;
}
