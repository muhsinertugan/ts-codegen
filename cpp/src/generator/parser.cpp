// ===========================================================================
// Phase 3 — regex-based parser implementation.
// Deliberately simple: bodies are flat (no nested braces), one field per line.
// Anything outside the supported subset is ignored rather than half-parsed.
// ===========================================================================
#include "generator/parser.hpp"

#include <algorithm>
#include <cstddef>
#include <regex>
#include <unordered_set>

namespace codegen_cli
{
    namespace
    {

        const std::unordered_set<std::string> kPrimitives = {"string", "number", "boolean"};

        std::string trim(const std::string &s)
        {
            const auto begin = s.find_first_not_of(" \t\r\n");
            if (begin == std::string::npos)
                return "";
            const auto end = s.find_last_not_of(" \t\r\n");
            return s.substr(begin, end - begin + 1);
        }

        std::vector<std::string> split(const std::string &s, char delim)
        {
            std::vector<std::string> parts;
            std::string cur;
            for (const char c : s)
            {
                if (c == delim)
                {
                    parts.push_back(cur);
                    cur.clear();
                }
                else
                {
                    cur.push_back(c);
                }
            }
            parts.push_back(cur);
            return parts;
        }

        // Index of the first comma at angle-bracket depth 0 (npos if none).
        std::size_t topLevelComma(const std::string &s)
        {
            int depth = 0;
            for (std::size_t i = 0; i < s.size(); ++i)
            {
                const char c = s[i];
                if (c == '<')
                    ++depth;
                else if (c == '>')
                    --depth;
                else if (c == ',' && depth == 0)
                    return i;
            }
            return std::string::npos;
        }

        // Strip block and line comments so the declaration regexes stay simple.
        std::string stripComments(const std::string &source)
        {
            std::string out =
                std::regex_replace(source, std::regex(R"(/\*[\s\S]*?\*/)"), "");
            return std::regex_replace(out, std::regex(R"(//[^\n]*)"), "");
        }

        struct RawDecl
        {
            std::size_t index;
            CppKind kind;
            std::string name;
            std::string body;
        };

        void collectKind(const std::string &src, const std::regex &re, CppKind kind,
                         std::vector<RawDecl> &out)
        {
            for (auto it = std::sregex_iterator(src.begin(), src.end(), re);
                 it != std::sregex_iterator(); ++it)
            {
                const std::smatch &m = *it;
                out.push_back({static_cast<std::size_t>(m.position(0)), kind,
                               m[1].str(), m[2].str()});
            }
        }

        // Every enum / interface / object-literal type alias, in source order.
        std::vector<RawDecl> collectDecls(const std::string &src)
        {
            std::vector<RawDecl> decls;
            collectKind(src,
                        std::regex(R"((?:export\s+)?enum\s+([A-Za-z_]\w*)\s*\{([^}]*)\})"),
                        CppKind::EnumClass, decls);
            collectKind(
                src,
                std::regex(R"((?:export\s+)?interface\s+([A-Za-z_]\w*)\s*\{([^}]*)\})"),
                CppKind::Struct, decls);
            collectKind(
                src,
                std::regex(R"((?:export\s+)?type\s+([A-Za-z_]\w*)\s*=\s*\{([^}]*)\})"),
                CppKind::Struct, decls);
            std::sort(decls.begin(), decls.end(),
                      [](const RawDecl &a, const RawDecl &b)
                      { return a.index < b.index; });
            return decls;
        }

        // Enum members become fields (name === member), mirroring the schema.
        // `wireValue` captures the TS string-enum literal (`Free = "free"`) so
        // Phase 4's generated to_json/from_json use the same wire value the TS
        // side does; a bare/numeric member falls back to using its own name.
        std::vector<FieldSchema> parseEnumMembers(const std::string &body)
        {
            std::vector<FieldSchema> members;
            const std::regex memberRe(R"re(^([A-Za-z_]\w*)\s*(?:=\s*"([^"]*)")?)re");
            for (const std::string &part : split(body, ','))
            {
                const std::string token = trim(part);
                if (token.empty())
                    continue;
                std::smatch m;
                std::string name = token;
                std::string wireValue;
                if (std::regex_search(token, m, memberRe))
                {
                    name = m[1].str();
                    wireValue = m[2].matched ? m[2].str() : name;
                }
                else
                {
                    wireValue = name;
                }
                FieldSchema field{name, name, FieldCategory::Enum, false, false};
                field.wireValue = wireValue;
                members.push_back(std::move(field));
            }
            return members;
        }

        FieldSchema parseField(const std::string &name, bool optional,
                               const std::string &typeExpr,
                               const std::unordered_set<std::string> &enumNames)
        {
            // Record<K, V> -> associative container. MVP: key and value must be
            // simple elements (no nested generics/arrays); otherwise fall through.
            std::smatch rec;
            if (std::regex_match(typeExpr, rec, std::regex(R"(^Record<(.+)>$)")))
            {
                const std::string inner = rec[1].str();
                const std::size_t comma = topLevelComma(inner);
                if (comma != std::string::npos)
                {
                    const std::string key = trim(inner.substr(0, comma));
                    const std::string value = trim(inner.substr(comma + 1));
                    if (!key.empty() && !value.empty() &&
                        key.find_first_of("<>[]") == std::string::npos &&
                        value.find_first_of("<>[]") == std::string::npos)
                        return {name, value, FieldCategory::Map, optional, false, key};
                }
            }

            std::string element = typeExpr;
            bool isArray = false;

            std::smatch m;
            if (std::regex_match(typeExpr, m, std::regex(R"(^(.+)\[\]$)")))
            {
                element = trim(m[1].str());
                isArray = true;
            }
            else if (std::regex_match(typeExpr, m, std::regex(R"(^Array<(.+)>$)")))
            {
                element = trim(m[1].str());
                isArray = true;
            }

            FieldCategory category;
            if (isArray)
                category = FieldCategory::Array;
            else if (kPrimitives.count(element) != 0)
                category = FieldCategory::Primitive;
            else if (enumNames.count(element) != 0)
                category = FieldCategory::Enum;
            else
                category = FieldCategory::Model;

            return {name, element, category, optional, isArray};
        }

        // Parse a flat interface/type body, one `name(?): Type` per line.
        std::vector<FieldSchema> parseFields(
            const std::string &body, const std::unordered_set<std::string> &enumNames)
        {
            std::vector<FieldSchema> fields;
            const std::regex fieldRe(R"(^([A-Za-z_]\w*)\s*(\??)\s*:\s*(.+)$)");
            // Fields may be separated by ';' and/or newlines; normalise to lines.
            std::string normalized = body;
            std::replace(normalized.begin(), normalized.end(), ';', '\n');
            for (const std::string &rawLine : split(normalized, '\n'))
            {
                std::string line = trim(rawLine);
                while (!line.empty() && (line.back() == ';' || line.back() == ','))
                    line.pop_back();
                line = trim(line);
                if (line.empty())
                    continue;
                std::smatch m;
                if (!std::regex_match(line, m, fieldRe))
                    continue;
                const bool optional = m[2].str() == "?";
                fields.push_back(parseField(m[1].str(), optional, trim(m[3].str()), enumNames));
            }
            return fields;
        }

    } // namespace

    std::vector<ModelSchema> parseModels(const std::string &source)
    {
        const std::string src = stripComments(source);
        const std::vector<RawDecl> decls = collectDecls(src);

        std::unordered_set<std::string> enumNames;
        for (const RawDecl &d : decls)
            if (d.kind == CppKind::EnumClass)
                enumNames.insert(d.name);

        std::vector<ModelSchema> schemas;
        schemas.reserve(decls.size());
        for (const RawDecl &d : decls)
        {
            if (d.kind == CppKind::EnumClass)
                schemas.push_back({d.name, CppKind::EnumClass, parseEnumMembers(d.body)});
            else
                schemas.push_back({d.name, CppKind::Struct, parseFields(d.body, enumNames)});
        }
        return schemas;
    }

} // namespace codegen_cli
