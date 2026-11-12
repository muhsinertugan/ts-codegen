#pragma once
// ===========================================================================
// Phase E — lowering: TypeScript declarations (ts_ast.hpp) -> C++ schemas.
// Evaluates the type-level TS (utility types, unions, literals, generics,
// keyof/typeof, intersections, cross-file imports) into ModelSchema/TypeRef,
// and orders each file's schemas so the emitters can print them top-down.
// ===========================================================================
#include <functional>
#include <string>
#include <vector>

#include "generator/schema.hpp"
#include "ts_ast.hpp"

namespace codegen_cli
{

    struct LoweredFile
    {
        std::string path;
        std::vector<ModelSchema> schemas; // emission order: enums, aliases, structs
        std::vector<std::string> errors;
        std::vector<std::string> includes; // paths of program files whose types this file uses
        std::vector<ModuleSchema> modules;
    };

    struct ModuleRef
    {
        const ts::TsFile *file = nullptr; // resolved program file
        bool external = false;            // a package import ("react-native"), not a model file
    };
    using ModuleResolver = std::function<ModuleRef(const ts::TsFile &from, const std::string &specifier)>;

    // Lowers every declaration of every file (in order). Errors are reported
    // per file; a file with errors must not be emitted.
    std::vector<LoweredFile> lowerProgram(const std::vector<const ts::TsFile *> &files,
                                          const ModuleResolver &resolveModule);

} // namespace codegen_cli
