#pragma once
// ===========================================================================
// TurboModule emitter.
// From one typed spec (`export interface Spec extends TurboModule` whose
// methods use the model types), generates everything else a C++ TurboModule
// needs, so the TS types stay the single source of truth:
//   <Native...>.ts          the loose spec React Native's codegen reads
//                           (values typed only by their JS kind)
//   <Name>.ts               the typed module for app code (a zero-cost cast
//                           of the native module to the typed Spec)
//   <Native...>.typed.h     a C++ base class whose pure virtual methods take /
//                           return models::X, AsyncCallback<...>, AsyncPromise<...>
//   ts_codegen_register.cpp registers every C++ module with React Native when
//                           the app loads (its global C++ module map, Android and iOS)
// The module class itself is the app's: `class <Name>Module : public
// facebook::react::<Native...>Typed` in "<Name>Module.h".
// ===========================================================================
#include <string>
#include <vector>

#include "generator/schema.hpp"
#include "generator/type_utils.hpp"

namespace ts_codegen
{

    // "NativeTypeConf" -> "TypeConf" (the wrapper / module class stem).
    std::string moduleBaseName(const ModuleSchema &m);

    std::string generateLooseSpecTs(const ModuleSchema &m, const SchemaLookup &lookup, const std::string &source);

    // `nativeSpecImport` / `typedSpecImport`: module paths (no extension) of
    // the loose spec and of the typed spec, relative to the wrapper file.
    std::string generateTypedWrapperTs(const ModuleSchema &m, const std::string &nativeSpecImport,
                                       const std::string &typedSpecImport, const std::string &source);

    // `rnSpecHeader`: the header RN's codegen writes for the app's specs
    // ("<codegenConfig.name>JSI.h"); `bridgingHeaders`: the generated
    // <model>.bridging.hpp files the methods' types need.
    std::string generateTypedModuleBase(const ModuleSchema &m, const std::string &rnSpecHeader,
                                        const std::vector<std::string> &bridgingHeaders, const std::string &source);

    // ts_codegen_register.cpp: registers the C++ modules in React Native's global C++ module map.
    std::string generateModuleRegistration(const std::vector<ModuleSchema> &modules);

} // namespace ts_codegen
