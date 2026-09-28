// ===========================================================================
// Phase 3 — generator CLI. Parses TS model files and writes C++ headers.
//
//   ./codegen_cli                          # regenerate the 3 gold models
//   ./codegen_cli --out DIR a.ts b.ts      # custom inputs / output directory
//
// Output defaults to cpp/generated/ so the hand-written cpp/include/models/
// stays as the gold-standard oracle the tests diff against.
// ===========================================================================
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "generator/emitter.hpp"
#include "generator/parser.hpp"

namespace fs = std::filesystem;

#ifndef CODEGEN_REPO_ROOT
#define CODEGEN_REPO_ROOT "."
#endif

namespace
{

    std::string readFile(const fs::path &path)
    {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    // user-profile.ts -> user_profile.hpp
    std::string headerName(const fs::path &tsFile)
    {
        std::string stem = tsFile.stem().string();
        std::replace(stem.begin(), stem.end(), '-', '_');
        return stem + ".hpp";
    }

} // namespace

int main(int argc, char **argv)
{
    const fs::path repoRoot = CODEGEN_REPO_ROOT;
    const fs::path modelsDir = repoRoot / "ts" / "src" / "models";
    fs::path outDir = repoRoot / "cpp" / "generated" / "models";
    std::vector<fs::path> inputs;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--out" && i + 1 < argc)
            outDir = argv[++i];
        else
            inputs.emplace_back(arg);
    }
    if (inputs.empty())
        for (const char *f : {"user-profile.ts", "api-response.ts", "app-config.ts"})
            inputs.push_back(modelsDir / f);

    std::error_code ec;
    fs::create_directories(outDir, ec);
    if (ec)
    {
        std::cerr << "cannot create " << outDir << ": " << ec.message() << '\n';
        return 1;
    }

    for (const fs::path &input : inputs)
    {
        const std::string source = readFile(input);
        if (source.empty())
        {
            std::cerr << "skip " << input << " (empty or unreadable)\n";
            continue;
        }
        const std::vector<codegen_cli::ModelSchema> schemas = codegen_cli::parseModels(source);
        if (schemas.empty())
        {
            std::cerr << "skip " << input << " (no supported models)\n";
            continue;
        }
        const fs::path rel = fs::relative(input, repoRoot, ec);
        const std::string relStr = ec ? input.string() : rel.string();
        const fs::path outPath = outDir / headerName(input);
        std::ofstream(outPath, std::ios::binary)
            << codegen_cli::generateHeader(schemas, relStr);
        std::cout << "generated " << fs::relative(outPath, repoRoot).string()
                  << " from " << relStr << " (" << schemas.size() << " types)\n";
    }
    return 0;
}
