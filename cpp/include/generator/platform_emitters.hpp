#pragma once
// ===========================================================================
// Kotlin and Swift emitters: the same schema the C++ headers come from,
// rendered as Kotlin / Swift types for *platform* TurboModules (modules
// implemented in Kotlin, Swift and Objective-C++ rather than C++).
//
// Models decode from / encode to the plain values React Native's maps
// convert to (`ReadableMap.toHashMap()` -> Map<String, Any?>, NSDictionary
// -> [String: Any]), so they don't depend on React Native and can be tested
// from plain JSON. The module adapters are the only React Native-facing part.
//
// Wire rules match the C++ path, with one deliberate difference: an enum
// value this build doesn't know decodes to `Unknown(raw)` instead of failing
// (a newer JS bundle delivered over the air must not break an older binary).
// ===========================================================================
#include <string>
#include <vector>

#include "generator/schema.hpp"
#include "generator/type_utils.hpp"

namespace codegen_cli
{

    struct KotlinOptions
    {
        std::string package; // e.g. "com.example.app.models"
    };

    struct SwiftOptions
    {
        std::string prefix; // prepended to every generated Swift type ("App")
    };

    // Model types of one TS file.
    std::string generateKotlinModels(const std::vector<ModelSchema> &schemas, const SchemaLookup &lookup,
                                     const KotlinOptions &options, const std::string &source);
    std::string generateSwiftModels(const std::vector<ModelSchema> &schemas, const SchemaLookup &lookup,
                                    const SwiftOptions &options, const std::string &source);

    // Shared runtime helpers (one file per package / module). The Kotlin one
    // is split: TypedNative.kt is plain Kotlin, TypedNativeRN.kt uses React Native.
    std::string generateKotlinRuntime(const KotlinOptions &options);
    std::string generateKotlinRnRuntime(const KotlinOptions &options);
    std::string generateSwiftRuntime(const SwiftOptions &options);

    // Typed adapter of one platform TurboModule:
    //   Kotlin: interface Native<X>Typed + one `<method>FromJs` helper per method,
    //           called from the module's override of RN's Native<X>Spec method
    //   Swift:  protocol Native<X>Typed + an @objc Native<X>TypedBridge the
    //           Objective-C++ module forwards RN's calls to
    std::string generateKotlinModule(const ModuleSchema &module, const SchemaLookup &lookup,
                                     const KotlinOptions &options, const std::string &source);
    std::string generateSwiftModule(const ModuleSchema &module, const SchemaLookup &lookup,
                                    const SwiftOptions &options, const std::string &source);

    // "catalog.ts" / "ts-features.ts" -> "Catalog" / "TsFeatures" (file names).
    std::string platformFileStem(const std::string &path);

} // namespace codegen_cli
