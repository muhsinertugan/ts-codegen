// ===========================================================================
// Phase 3 — generator CLI. Parses TS model files and writes C++ headers:
// <model>.hpp (structs/enums + JSON) and, since Phase D, <model>.bridging.hpp
// (React Native JSI Bridging<T> for the same types).
//
//   ./ts-codegen                          # regenerate every model in ts/src/models
//   ./ts-codegen --out DIR a.ts b.ts      # custom inputs / output directory
//   ./ts-codegen --help                   # every option (kUsage below)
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
#include "generator/type_utils.hpp"

namespace fs = std::filesystem;

#ifndef TS_CODEGEN_REPO_ROOT
#define TS_CODEGEN_REPO_ROOT "."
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
        std::string stem = ts_codegen::stripTsExtension(tsFile.filename().string());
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
    // output (cpp/generated/models). Tried in order: --root, $TS_CODEGEN_REPO_ROOT,
    // the checkout this binary was built from (if it's still there), then the
    // working directory and its parents. Empty if none of them is the repo.
    fs::path findRepoRoot(const fs::path &explicitRoot)
    {
        if (!explicitRoot.empty())
            return explicitRoot;
        if (const char *env = std::getenv("TS_CODEGEN_REPO_ROOT"); env && *env)
            return env;
        if (isRepoRoot(TS_CODEGEN_REPO_ROOT))
            return TS_CODEGEN_REPO_ROOT;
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
        R"(usage: ts-codegen [options] [file.ts ...]

Generates C++ model headers (<model>.hpp, <model>.bridging.hpp) from TypeScript
models. With no files, regenerates every model in <repo>/ts/src/models.
Files the inputs import (relative imports) are generated too.

options:
  --out DIR                 C++ model headers (default: <repo>/cpp/generated/models)
  --root DIR                the repo root, for the defaults above. Otherwise:
                            $TS_CODEGEN_REPO_ROOT, the checkout this binary was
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

    // --- command line --------------------------------------------------------

    struct Options
    {
        fs::path root, out, specOut, wrapperOut, nativeOut, kotlinOut, swiftOut;
        std::string rnSpecHeader = "AppSpecsJSI.h";
        ts_codegen::KotlinOptions kotlin;
        ts_codegen::SwiftOptions swift;
        std::vector<std::string> platformModules;
        std::vector<std::string> inputs;
    };

    int usageError(const std::string &message)
    {
        std::cerr << "ts-codegen: " << message << "\n(run ts-codegen --help for usage)\n";
        return 2;
    }

    // Reads the command line into `o`. Returns an exit code when the run stops
    // here (--help, bad usage).
    std::optional<int> parseArgs(int argc, char **argv, Options &o)
    {
        bool onlyFiles = false; // after "--", everything is a file
        for (int i = 1; i < argc; ++i)
        {
            const std::string arg = argv[i];
            if (onlyFiles || arg.empty() || arg[0] != '-')
            {
                o.inputs.push_back(arg);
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
                pathValue = &o.out;
            else if (arg == "--root")
                pathValue = &o.root;
            else if (arg == "--rn-spec-out")
                pathValue = &o.specOut;
            else if (arg == "--rn-wrapper-out")
                pathValue = &o.wrapperOut;
            else if (arg == "--rn-native-out")
                pathValue = &o.nativeOut;
            else if (arg == "--rn-spec-header")
                stringValue = &o.rnSpecHeader;
            else if (arg == "--kotlin-out")
                pathValue = &o.kotlinOut;
            else if (arg == "--kotlin-package")
                stringValue = &o.kotlin.package;
            else if (arg == "--swift-out")
                pathValue = &o.swiftOut;
            else if (arg == "--swift-prefix")
                stringValue = &o.swift.prefix;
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
                o.platformModules.push_back(value);
        }
        return std::nullopt;
    }

    // Fills in what wasn't given (inputs, --out, --rn-native-out) from the repo
    // root, and checks the options that go together. Returns an exit code on
    // bad usage.
    std::optional<int> applyDefaults(Options &o, const fs::path &repoRoot)
    {
        // The repo root is only needed for the defaults: no files, or no --out.
        const bool needsRoot = o.inputs.empty() || o.out.empty();
        if (needsRoot && repoRoot.empty())
            return usageError(std::string("can't find the repo root (ts/src/models) for the default ") +
                              (o.inputs.empty() ? "input files" : "--out") +
                              "; pass --root DIR or set TS_CODEGEN_REPO_ROOT" +
                              (o.inputs.empty() ? ", or pass the .ts files" : ", or pass --out DIR"));
        const fs::path modelsDir = repoRoot / "ts" / "src" / "models";
        if (o.inputs.empty() && !fs::is_directory(modelsDir))
            return usageError("no input files, and " + modelsDir.string() + " is not a directory");
        if (o.out.empty())
            o.out = repoRoot / "cpp" / "generated" / "models";
        if (o.nativeOut.empty())
            o.nativeOut = o.out;
        if (o.inputs.empty())
        {
            // Every model file in the folder except index.ts, which only re-exports.
            for (const fs::directory_entry &entry : fs::directory_iterator(modelsDir))
            {
                const fs::path &p = entry.path();
                if (p.extension() == ".ts" && p.filename() != "index.ts")
                    o.inputs.push_back(p.string());
            }
            std::sort(o.inputs.begin(), o.inputs.end());
        }
        if (!o.kotlinOut.empty() && o.kotlin.package.empty())
            return usageError("--kotlin-out needs --kotlin-package");
        return std::nullopt;
    }

    bool createOutputDirs(const Options &o)
    {
        for (const fs::path &dir : {o.out, o.specOut, o.wrapperOut, o.nativeOut, o.kotlinOut, o.swiftOut})
        {
            if (dir.empty())
                continue;
            std::error_code ec;
            fs::create_directories(dir, ec);
            if (ec)
            {
                std::cerr << "cannot create " << dir << ": " << ec.message() << '\n';
                return false;
            }
        }
        return true;
    }

    // --- generation ------------------------------------------------------------

    // Writes everything generated from a parsed program, file by file. A file
    // with errors gets nothing written; the others are unaffected.
    class Generator
    {
    public:
        Generator(const Options &o, const fs::path &repoRoot, const std::vector<ts_codegen::ProgramFile> &program)
            : o_(o), repoRoot_(repoRoot)
        {
            for (const ts_codegen::ProgramFile &file : program)
            {
                byPath_[file.path] = &file;
                // Types from every file, so a header can see the ones it imports.
                for (const ts_codegen::ModelSchema &s : file.result.schemas)
                    allTypes_[s.name] = &s;
            }
            context_.lookup = [this](const std::string &name) -> const ts_codegen::ModelSchema *
            {
                const auto it = allTypes_.find(name);
                return it == allTypes_.end() ? nullptr : it->second;
            };
        }

        void generate(const ts_codegen::ProgramFile &file)
        {
            const std::string relStr = displayPath(file.path, repoRoot_);
            const std::vector<std::string> errors = errorsOf(file, relStr);
            if (errors.empty() && file.result.schemas.empty() && file.result.modules.empty())
                return; // e.g. an index.ts that only re-exports
            if (!errors.empty())
            {
                // Refuse to write a header we know is wrong or won't compile.
                for (const std::string &error : errors)
                    std::cerr << relStr << ": error: " << error << '\n';
                ++failures_;
                return;
            }
            const std::string stamp = stampFor(file);
            const std::string stem = headerStem(file.path);
            context_.includes.clear();
            for (const std::string &dep : file.result.includes)
                context_.includes.push_back(headerStem(dep) + ".hpp");
            if (!file.result.schemas.empty())
                writeModels(file, stem, relStr, stamp);
            for (const ts_codegen::ModuleSchema &module : file.result.modules)
                writeModule(file, module, stem, relStr, stamp);
        }

        // Files generated from all inputs together; returns the exit code.
        int finish()
        {
            if (!cxxModules_.empty() && failures_ == 0)
                writeIfChanged(o_.nativeOut / "ts_codegen_modules.h", ts_codegen::generateModuleRegistry(cxxModules_));
            if (!o_.kotlinOut.empty() && failures_ == 0)
            {
                writeIfChanged(o_.kotlinOut / "TsCodegen.kt", ts_codegen::generateKotlinRuntime(o_.kotlin));
                writeIfChanged(o_.kotlinOut / "TsCodegenRN.kt", ts_codegen::generateKotlinRnRuntime(o_.kotlin));
            }
            if (!o_.swiftOut.empty() && failures_ == 0)
                writeIfChanged(o_.swiftOut / (o_.swift.prefix + "TsCodegen.swift"), ts_codegen::generateSwiftRuntime(o_.swift));
            if (failures_ != 0)
                std::cerr << failures_ << " file(s) failed; no header written for them\n";
            return failures_ == 0 ? 0 : 1;
        }

    private:
        const Options &o_;
        const fs::path repoRoot_;
        std::map<std::string, const ts_codegen::ProgramFile *> byPath_;
        std::map<std::string, const ts_codegen::ModelSchema *> allTypes_;
        ts_codegen::HeaderContext context_;
        std::map<std::string, std::string> stemOwner_; // header stem -> the file that generates it
        std::vector<ts_codegen::ModuleSchema> cxxModules_;
        int failures_ = 0;

        // The parser's errors plus what only the CLI can know.
        std::vector<std::string> errorsOf(const ts_codegen::ProgramFile &file, const std::string &relStr)
        {
            std::vector<std::string> errors = file.result.errors;
            const std::string stem = headerStem(file.path);
            if (const auto [it, inserted] = stemOwner_.emplace(stem, relStr); !inserted)
                errors.push_back("generates " + stem + ".hpp, like " + it->second + " (rename one of the files)");
            if (!file.result.modules.empty() && (o_.specOut.empty() || o_.wrapperOut.empty()))
                errors.push_back("declares a TurboModule spec: pass --rn-spec-out and --rn-wrapper-out");
            if (errors.empty() && file.result.schemas.empty() && file.result.modules.empty() && isEntry(file))
                errors.push_back("no supported models");
            return errors;
        }

        bool isEntry(const ts_codegen::ProgramFile &file) const
        {
            return std::find_if(o_.inputs.begin(), o_.inputs.end(), [&](const std::string &in)
                                { return fs::path(in).lexically_normal() == fs::path(file.path).lexically_normal(); }) != o_.inputs.end();
        }

        // Source checksum: the file plus everything it imports, transitively,
        // imports in sorted order after the file itself.
        std::string stampFor(const ts_codegen::ProgramFile &entry) const
        {
            std::vector<std::string> seen = {entry.path};
            for (std::size_t i = 0; i < seen.size(); ++i)
                if (const auto it = byPath_.find(seen[i]); it != byPath_.end())
                    for (const std::string &dep : it->second->result.imports)
                        if (std::find(seen.begin(), seen.end(), dep) == seen.end())
                            seen.push_back(dep);
            std::sort(seen.begin() + 1, seen.end());
            std::vector<ts_codegen::StampSource> sources;
            for (const std::string &path : seen)
                sources.push_back({displayPath(path, repoRoot_), readFile(path).value_or("")});
            return ts_codegen::stampLine(sources);
        }

        static void write(const fs::path &path, const std::string &content, const std::string &stamp)
        {
            writeIfChanged(path, ts_codegen::insertStamp(content, stamp));
        }

        // <stem>.hpp, <stem>.bridging.hpp, and the Kotlin / Swift models.
        void writeModels(const ts_codegen::ProgramFile &file, const std::string &stem, const std::string &relStr,
                         const std::string &stamp)
        {
            const std::vector<ts_codegen::ModelSchema> &schemas = file.result.schemas;
            const std::string modelHeader = stem + ".hpp";
            const fs::path outPath = o_.out / modelHeader;
            write(outPath, ts_codegen::generateHeader(schemas, relStr, context_), stamp);
            write(o_.out / (stem + ".bridging.hpp"), ts_codegen::generateBridgingHeader(schemas, modelHeader, relStr, context_), stamp);
            std::cout << "generated " << displayPath(outPath, repoRoot_) << " from " << relStr << " ("
                      << schemas.size() << " types)\n";
            const std::string platformStem = ts_codegen::platformFileStem(file.path);
            if (!o_.kotlinOut.empty())
                write(o_.kotlinOut / (platformStem + ".kt"),
                      ts_codegen::generateKotlinModels(schemas, context_.lookup, o_.kotlin, relStr), stamp);
            if (!o_.swiftOut.empty())
                write(o_.swiftOut / (o_.swift.prefix + platformStem + ".swift"),
                      ts_codegen::generateSwiftModels(schemas, context_.lookup, o_.swift, relStr), stamp);
        }

        // A TurboModule spec: the loose spec and typed wrapper (TS), then a C++
        // base class and iOS provider, or Kotlin / Swift adapters for a
        // platform module.
        void writeModule(const ts_codegen::ProgramFile &file, const ts_codegen::ModuleSchema &module, const std::string &stem,
                         const std::string &relStr, const std::string &stamp)
        {
            // the bridging headers this module's types need (its own file's first)
            std::vector<std::string> bridging;
            if (!file.result.schemas.empty())
                bridging.push_back(stem + ".bridging.hpp");
            for (const std::string &dep : file.result.includes)
                bridging.push_back(headerStem(dep) + ".bridging.hpp");
            const std::string name = ts_codegen::moduleBaseName(module);
            const auto importPath = [](const fs::path &from, const fs::path &to)
            {
                const std::string rel = ts_codegen::stripTsExtension(
                    fs::relative(to, fs::absolute(from).lexically_normal()).generic_string());
                return rel.rfind("../", 0) == 0 ? rel : "./" + rel;
            };
            const fs::path wrapperDir = fs::absolute(o_.wrapperOut).lexically_normal();
            write(o_.specOut / (module.name + ".ts"), ts_codegen::generateLooseSpecTs(module, context_.lookup, relStr), stamp);
            write(o_.wrapperOut / (name + ".ts"),
                  ts_codegen::generateTypedWrapperTs(module, importPath(wrapperDir, fs::absolute(o_.specOut / module.name)),
                                                     importPath(wrapperDir, fs::absolute(file.path)), relStr),
                  stamp);
            const bool platform = std::find(o_.platformModules.begin(), o_.platformModules.end(), module.name) != o_.platformModules.end();
            if (platform)
            {
                // Kotlin / Swift module: typed adapters instead of a C++ base class
                if (!o_.kotlinOut.empty())
                    write(o_.kotlinOut / (module.name + "Typed.kt"),
                          ts_codegen::generateKotlinModule(module, context_.lookup, o_.kotlin, relStr), stamp);
                if (!o_.swiftOut.empty())
                    write(o_.swiftOut / (o_.swift.prefix + module.name + "Typed.swift"),
                          ts_codegen::generateSwiftModule(module, context_.lookup, o_.swift, relStr), stamp);
                if (o_.kotlinOut.empty() && o_.swiftOut.empty())
                    std::cerr << relStr << ": warning: " << module.name
                              << " is a platform module but neither --kotlin-out nor --swift-out is set\n";
            }
            else
            {
                write(o_.nativeOut / (module.name + ".typed.h"),
                      ts_codegen::generateTypedModuleBase(module, o_.rnSpecHeader, bridging, relStr), stamp);
                write(o_.nativeOut / (module.name + "Provider.mm"), ts_codegen::generateModuleProviderMm(module), stamp);
                cxxModules_.push_back(module);
            }
            std::cout << "generated " << (platform ? "platform " : "") << "TurboModule " << module.name << " from " << relStr
                      << " (" << module.methods.size() << " methods)\n";
        }
    };

} // namespace

int main(int argc, char **argv)
{
    Options o;
    if (const std::optional<int> exitCode = parseArgs(argc, argv, o))
        return *exitCode;
    const fs::path repoRoot = findRepoRoot(o.root);
    if (const std::optional<int> exitCode = applyDefaults(o, repoRoot))
        return *exitCode;
    if (!createOutputDirs(o))
        return 1;

    const std::vector<ts_codegen::ProgramFile> program = ts_codegen::parseProgram(o.inputs, readFile);
    Generator generator(o, repoRoot, program);
    for (const ts_codegen::ProgramFile &file : program)
        generator.generate(file);
    return generator.finish();
}
