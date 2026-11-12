#pragma once
// ===========================================================================
// Phase D — JSI bridging emitter.
// For the same `ModelSchema[]` the model header was generated from, emits
// `<model>.bridging.hpp`: a `facebook::react::Bridging<models::X>`
// specialization per enum and struct (partial specializations for generic
// structs, full ones for each std::variant). With it, a C++ TurboModule
// method can declare `models::X` as a parameter or return type and React
// Native's own generated spec converts it (via bridging::callFromJs) — the
// native side never sees ReadableMap / NSDictionary / jsi::Object.
//
// Kept in its own file so <model>.hpp stays free of React Native: only code
// built inside an RN app (C++20, RN headers on the include path) includes it.
// ===========================================================================
#include <string>
#include <vector>

#include "generator/emitter.hpp"
#include "generator/schema.hpp"

namespace codegen_cli
{

    // `modelHeader` is the file name of the matching model header (e.g.
    // "catalog.hpp"); it — and the bridging headers of `context.includes` —
    // are included relative to the bridging header, so all sit in one directory.
    std::string generateBridgingHeader(const std::vector<ModelSchema> &schemas,
                                       const std::string &modelHeader,
                                       const std::string &source = "TypeScript models",
                                       const HeaderContext &context = {});

} // namespace codegen_cli
