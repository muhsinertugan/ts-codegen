// ===========================================================================
// TypeScript tokenizer (lex): identifiers, numbers, strings with escapes,
// template literals, punctuation, comments. See ts_ast.hpp.
// ===========================================================================
#include "ts_ast.hpp"

#include <cctype>
#include <cstdlib>
#include <stdexcept>

namespace ts_codegen::ts
{
    namespace
    {

        // --- tokenizer ---------------------------------------------------------

        bool identStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }
        bool identPart(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }

        void appendUtf8(std::string &out, unsigned long cp)
        {
            if (cp < 0x80)
                out.push_back(static_cast<char>(cp));
            else if (cp < 0x800)
            {
                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else if (cp < 0x10000)
            {
                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }

        // Decodes one escape sequence starting after the backslash at src[i].
        void decodeEscape(const std::string &src, std::size_t &i, std::string &out)
        {
            const char c = src[i++];
            switch (c)
            {
            case 'n':
                out.push_back('\n');
                return;
            case 't':
                out.push_back('\t');
                return;
            case 'r':
                out.push_back('\r');
                return;
            case 'b':
                out.push_back('\b');
                return;
            case 'f':
                out.push_back('\f');
                return;
            case 'v':
                out.push_back('\v');
                return;
            case '0':
                out.push_back('\0');
                return;
            case '\n':
                return; // line continuation
            case 'x':
            {
                const unsigned long cp = std::strtoul(src.substr(i, 2).c_str(), nullptr, 16);
                i += 2;
                appendUtf8(out, cp);
                return;
            }
            case 'u':
            {
                unsigned long cp = 0;
                if (i < src.size() && src[i] == '{')
                {
                    const std::size_t close = src.find('}', i);
                    cp = std::strtoul(src.substr(i + 1, close - i - 1).c_str(), nullptr, 16);
                    i = close + 1;
                }
                else
                {
                    cp = std::strtoul(src.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    // surrogate pair
                    if (cp >= 0xD800 && cp <= 0xDBFF && src.compare(i, 2, "\\u") == 0)
                    {
                        const unsigned long lo = std::strtoul(src.substr(i + 2, 4).c_str(), nullptr, 16);
                        if (lo >= 0xDC00 && lo <= 0xDFFF)
                        {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            i += 6;
                        }
                    }
                }
                appendUtf8(out, cp);
                return;
            }
            default:
                out.push_back(c);
            }
        }

        // Skips a quoted string/template starting at src[i] (the quote) without decoding.
        void skipQuoted(const std::string &src, std::size_t &i)
        {
            const char q = src[i++];
            while (i < src.size() && src[i] != q)
            {
                if (src[i] == '\\')
                    ++i;
                else if (q == '`' && src[i] == '$' && i + 1 < src.size() && src[i + 1] == '{')
                {
                    int depth = 0;
                    for (i += 1; i < src.size(); ++i)
                    {
                        if (src[i] == '{')
                            ++depth;
                        else if (src[i] == '}' && --depth == 0)
                            break;
                        else if (src[i] == '"' || src[i] == '\'' || src[i] == '`')
                        {
                            skipQuoted(src, i);
                            --i;
                        }
                    }
                }
                ++i;
            }
            ++i;
        }

    } // namespace

    std::vector<Token> lex(const std::string &src, std::vector<std::string> &errors)
    {
        std::vector<Token> tokens;
        std::size_t i = 0;
        int line = 1;
        bool newline = true;
        std::string doc; // pending /** ... */ text, attached to the next token
        auto push = [&](Token t)
        {
            t.line = line;
            t.newlineBefore = newline;
            t.doc = std::move(doc);
            doc.clear();
            newline = false;
            tokens.push_back(std::move(t));
        };

        while (i < src.size())
        {
            const char c = src[i];
            if (c == '\n')
            {
                ++line;
                newline = true;
                ++i;
                continue;
            }
            if (std::isspace(static_cast<unsigned char>(c)))
            {
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < src.size() && src[i + 1] == '/')
            {
                while (i < src.size() && src[i] != '\n')
                    ++i;
                continue;
            }
            if (c == '/' && i + 1 < src.size() && src[i + 1] == '*')
            {
                const std::size_t end = src.find("*/", i + 2);
                const std::size_t stop = end == std::string::npos ? src.size() : end + 2;
                if (src.compare(i, 3, "/**") == 0)
                    doc = src.substr(i, stop - i);
                for (std::size_t k = i; k < stop; ++k)
                    if (src[k] == '\n')
                    {
                        ++line;
                        newline = true;
                    }
                i = stop;
                continue;
            }
            if (identStart(c))
            {
                const std::size_t start = i;
                while (i < src.size() && identPart(src[i]))
                    ++i;
                push({Token::Kind::Ident, src.substr(start, i - start)});
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c)) ||
                (c == '.' && i + 1 < src.size() && std::isdigit(static_cast<unsigned char>(src[i + 1]))))
            {
                const std::size_t start = i;
                while (i < src.size() && (identPart(src[i]) || src[i] == '.' ||
                                          ((src[i] == '+' || src[i] == '-') && (src[i - 1] == 'e' || src[i - 1] == 'E') &&
                                           !(src[start] == '0' && start + 1 < src.size() && (src[start + 1] == 'x' || src[start + 1] == 'X')))))
                    ++i;
                Token t{Token::Kind::Number, src.substr(start, i - start)};
                std::string digits;
                for (const char d : t.text)
                    if (d != '_')
                        digits.push_back(d);
                if (!digits.empty() && digits.back() == 'n')
                {
                    t.bigint = true;
                    digits.pop_back();
                }
                if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X'))
                    t.number = static_cast<double>(std::strtoull(digits.c_str() + 2, nullptr, 16));
                else if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'b' || digits[1] == 'B'))
                    t.number = static_cast<double>(std::strtoull(digits.c_str() + 2, nullptr, 2));
                else if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'o' || digits[1] == 'O'))
                    t.number = static_cast<double>(std::strtoull(digits.c_str() + 2, nullptr, 8));
                else
                    t.number = std::strtod(digits.c_str(), nullptr);
                push(std::move(t));
                continue;
            }
            if (c == '"' || c == '\'')
            {
                Token t{Token::Kind::String, ""};
                ++i;
                while (i < src.size() && src[i] != c && src[i] != '\n')
                {
                    if (src[i] == '\\')
                    {
                        ++i;
                        decodeEscape(src, i, t.text);
                    }
                    else
                        t.text.push_back(src[i++]);
                }
                if (i >= src.size() || src[i] != c)
                    errors.push_back("line " + std::to_string(line) + ": unterminated string literal");
                ++i;
                push(std::move(t));
                continue;
            }
            if (c == '`')
            {
                Token t{Token::Kind::Template, ""};
                std::string quasi;
                ++i;
                while (i < src.size() && src[i] != '`')
                {
                    if (src[i] == '\\')
                    {
                        ++i;
                        decodeEscape(src, i, quasi);
                    }
                    else if (src[i] == '$' && i + 1 < src.size() && src[i + 1] == '{')
                    {
                        t.quasis.push_back(quasi);
                        quasi.clear();
                        i += 2;
                        const std::size_t start = i;
                        int depth = 1;
                        while (i < src.size())
                        {
                            if (src[i] == '{')
                                ++depth;
                            else if (src[i] == '}' && --depth == 0)
                                break;
                            else if (src[i] == '"' || src[i] == '\'' || src[i] == '`')
                            {
                                skipQuoted(src, i);
                                continue;
                            }
                            ++i;
                        }
                        t.holes.push_back(src.substr(start, i - start));
                        ++i;
                    }
                    else
                    {
                        if (src[i] == '\n')
                            ++line;
                        quasi.push_back(src[i++]);
                    }
                }
                t.quasis.push_back(quasi);
                ++i;
                push(std::move(t));
                continue;
            }
            if (src.compare(i, 3, "...") == 0)
            {
                push({Token::Kind::Punct, "..."});
                i += 3;
                continue;
            }
            if (src.compare(i, 2, "=>") == 0)
            {
                push({Token::Kind::Punct, "=>"});
                i += 2;
                continue;
            }
            push({Token::Kind::Punct, std::string(1, c)});
            ++i;
        }
        Token end{Token::Kind::End, ""};
        end.line = line;
        end.newlineBefore = true;
        tokens.push_back(end);
        return tokens;
    }

} // namespace ts_codegen::ts
