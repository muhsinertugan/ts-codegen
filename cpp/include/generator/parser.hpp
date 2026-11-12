#pragma once
// ===========================================================================
// TypeScript model parser (hand-written; no TypeScript compiler API).
// Phase 3 started it as a regex extractor for a flat subset; Phase E replaced
// that with a tokenizer + recursive-descent parser for TS type syntax and a
// lowering pass that evaluates it (utility types, unions, literals, generics,
// keyof/typeof, intersections, imports) into `ModelSchema[]`.
// ===========================================================================
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "generator/schema.hpp"

namespace codegen_cli
{

    struct ParseResult
    {
        // In emission order: enums, then aliases, then structs (each after
        // what it depends on), including types synthesized for inline
        // object types, literal unions, utility types, ...
        std::vector<ModelSchema> schemas;
        // Anything that can't be represented faithfully. A non-empty list
        // means the generated header would be wrong or wouldn't compile, so
        // callers must refuse to emit it.
        std::vector<std::string> errors;
        // Paths of other program files whose types this file uses (their
        // headers must be included).
        std::vector<std::string> includes;
        // TurboModule specs declared in this file (`interface Spec extends TurboModule`).
        std::vector<ModuleSchema> modules;
        // Paths of every program file this one imports or re-exports from
        // (resolved relative imports, used or not) — what its output depends on.
        std::vector<std::string> imports;
    };

    // Parse and validate one self-contained TypeScript source.
    ParseResult parseModelsChecked(const std::string &source);

    // Schemas only, diagnostics discarded (for tests probing partial input).
    std::vector<ModelSchema> parseModels(const std::string &source);

    struct ProgramFile
    {
        std::string path;
        ParseResult result;
    };

    // Reads a file's contents, or nullopt if it doesn't exist.
    using FileReader = std::function<std::optional<std::string>(const std::string &path)>;

    // Parses `entries` plus every file they (transitively) import with a
    // relative specifier ("./money", "../shared/ids", "./models" -> index.ts).
    // Types may be imported, re-exported, renamed (`import { A as B }`) or
    // namespace-imported (`import * as M` -> M.Money).
    std::vector<ProgramFile> parseProgram(const std::vector<std::string> &entries, const FileReader &read);

} // namespace codegen_cli
