#include "generator/source_stamp.hpp"

#include <cstdio>

namespace codegen_cli
{

    std::uint64_t fnv1a64(const std::string &bytes, std::uint64_t hash)
    {
        for (const char c : bytes)
        {
            hash ^= static_cast<unsigned char>(c);
            hash *= 0x100000001b3ULL;
        }
        return hash;
    }

    std::string sourcesHash(const std::vector<StampSource> &sources)
    {
        std::uint64_t hash = 0xcbf29ce484222325ULL;
        for (const StampSource &source : sources)
        {
            hash = fnv1a64(source.contents, hash);
            hash = fnv1a64(std::string(1, '\0'), hash);
        }
        char hex[17];
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(hash));
        return hex;
    }

    std::string stampLine(const std::vector<StampSource> &sources)
    {
        std::string line = "typed-native-sources: fnv1a64=" + sourcesHash(sources) + " ";
        for (std::size_t i = 0; i < sources.size(); ++i)
            line += (i ? "|" : "") + sources[i].shownPath;
        return line;
    }

    std::string insertStamp(const std::string &content, const std::string &line)
    {
        const std::size_t at = content.find("AUTO-GENERATED from");
        if (at == std::string::npos)
            return content;
        const std::size_t lineStart = content.rfind('\n', at) == std::string::npos ? 0 : content.rfind('\n', at) + 1;
        const std::size_t lineEnd = content.find('\n', at);
        if (lineEnd == std::string::npos)
            return content;
        // the comment marker: what precedes "AUTO-GENERATED" on its line, trimmed
        std::string marker = content.substr(lineStart, at - lineStart);
        while (!marker.empty() && marker.back() == ' ')
            marker.pop_back();
        if (marker.empty())
            marker = "//";
        return content.substr(0, lineEnd + 1) + marker + " " + line + "\n" + content.substr(lineEnd + 1);
    }

} // namespace codegen_cli
