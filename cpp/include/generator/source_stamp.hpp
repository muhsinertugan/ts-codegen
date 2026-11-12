#pragma once
// ===========================================================================
// Phase 6 — source checksums. Every file generated from a TypeScript source
// carries one extra comment line right after its "AUTO-GENERATED from" line:
//
//   // typed-native-sources: fnv1a64=<16 hex digits> <source>|<import>|...
//
// The hash covers the contents (not the paths) of the source file and every
// file it imports, transitively, so tools/rn/generate.js --verify can tell a
// generated file is out of date by re-hashing the TS, without running the
// generator. FNV-1a 64 is a change detector, not a security measure.
// ===========================================================================
#include <cstdint>
#include <string>
#include <vector>

namespace codegen_cli
{

    // FNV-1a 64-bit over raw bytes (offset basis 0xcbf29ce484222325, prime 0x100000001b3).
    std::uint64_t fnv1a64(const std::string &bytes, std::uint64_t hash = 0xcbf29ce484222325ULL);

    struct StampSource
    {
        std::string shownPath; // as written into the stamp; resolved by the verifier
        std::string contents;
    };

    // The hash of the sources in order (entry first), each followed by a 0 byte.
    std::string sourcesHash(const std::vector<StampSource> &sources);

    // The stamp line itself, without the comment marker or newline:
    // "typed-native-sources: fnv1a64=<hash> <path>|<path>..."
    std::string stampLine(const std::vector<StampSource> &sources);

    // Inserts "<marker> <stampLine>" after the first line containing
    // "AUTO-GENERATED from", reusing that line's comment marker ("//", "#").
    // Content without such a line is returned unchanged.
    std::string insertStamp(const std::string &content, const std::string &line);

} // namespace codegen_cli
