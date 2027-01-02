// Copyright (c) 2026 bgzsdzzl
// ALSL lexer implementation.
#include "Lexer.h"

#include <cctype>
#include <cstring>
#include <utility>

namespace aether_lumina_rhi {
namespace alsl_detail {

bool isIdentStart(char c) noexcept {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isIdentPart(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isDigit(char c) noexcept {
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

bool isPunct(const Token& t, const char* s) noexcept {
    return t.kind == TokKind::Punct && t.text == s;
}

bool isIdent(const Token& t, const char* s) noexcept {
    return t.kind == TokKind::Ident && t.text == s;
}

std::string trim(const std::string& s) noexcept {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool parseInt(const std::string& s, int& value) noexcept {
    if (s.empty()) return false;
    size_t pos = 0;
    try {
        long long v = std::stoll(s, &pos, 0);
        if (pos != s.size() || v < 0 || v > 2147483647LL) return false;
        value = static_cast<int>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool startsWith(const std::string& s, const char* prefix) noexcept {
    return s.compare(0, std::strlen(prefix), prefix) == 0;
}

const char* const kMultiPunct[] = {
    "[[", "]]", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
    "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "++", "--", "::", "->",
};

std::vector<Token> lex(const std::string& src, bool& ok) {
    std::vector<Token> out;
    size_t i = 0;
    int line = 1;
    bool lineStart = true;
    bool space = false;
    ok = true;
    const auto add = [&](TokKind kind, std::string text, int tokLine) {
        out.push_back({kind, std::move(text), tokLine, space});
        space = false;
    };

    while (i < src.size()) {
        const char c = src[i];
        if (c == '\n') {
            ++line;
            lineStart = true;
            space = true;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            space = true;
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            space = true;
            i += 2;
            while (i < src.size() && src[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            space = true;
            i += 2;
            while (i + 1 < src.size() && !(src[i] == '*' && src[i + 1] == '/')) {
                if (src[i] == '\n') ++line;
                ++i;
            }
            if (i + 1 >= src.size()) {
                ok = false;
                add(TokKind::End, "unterminated block comment", line);
                return out;
            }
            i += 2;
            continue;
        }
        if (c == '#' && lineStart) {
            size_t start = i;
            const int tokLine = line;
            while (i < src.size()) {
                if (src[i] == '\\' && i + 1 < src.size() && src[i + 1] == '\n') {
                    ++line;
                    i += 2;
                    continue;
                }
                if (src[i] == '\n') break;
                ++i;
            }
            add(TokKind::Preproc, src.substr(start, i - start), tokLine);
            lineStart = false;
            continue;
        }
        lineStart = false;

        if (c == '"' || c == '\'') {
            const char quote = c;
            const int tokLine = line;
            size_t start = i++;
            while (i < src.size() && src[i] != quote) {
                if (src[i] == '\\' && i + 1 < src.size()) ++i;
                if (src[i] == '\n') ++line;
                ++i;
            }
            if (i >= src.size()) {
                ok = false;
                add(TokKind::End, "unterminated string literal", tokLine);
                return out;
            }
            ++i;
            add(TokKind::String, src.substr(start, i - start), tokLine);
            continue;
        }
        if (isIdentStart(c)) {
            const int tokLine = line;
            size_t start = i++;
            while (i < src.size() && isIdentPart(src[i])) ++i;
            add(TokKind::Ident, src.substr(start, i - start), tokLine);
            continue;
        }
        if (isDigit(c) || (c == '.' && i + 1 < src.size() && isDigit(src[i + 1]))) {
            const int tokLine = line;
            size_t start = i++;
            while (i < src.size() && (isIdentPart(src[i]) || src[i] == '.')) {
                if ((src[i] == '+' || src[i] == '-') && i > start &&
                    (src[i - 1] == 'e' || src[i - 1] == 'E' ||
                     src[i - 1] == 'p' || src[i - 1] == 'P')) {
                    ++i;
                    continue;
                }
                if (!isIdentPart(src[i]) && src[i] != '.') break;
                ++i;
            }
            add(TokKind::Number, src.substr(start, i - start), tokLine);
            continue;
        }
        bool matched = false;
        for (const char* p : kMultiPunct) {
            const size_t n = std::strlen(p);
            if (i + n <= src.size() && src.compare(i, n, p) == 0) {
                add(TokKind::Punct, p, line);
                i += n;
                matched = true;
                break;
            }
        }
        if (!matched) {
            add(TokKind::Punct, std::string(1, c), line);
            ++i;
        }
    }
    out.push_back({TokKind::End, "", line, space});
    return out;
}

}  // namespace alsl_detail
}  // namespace aether_lumina_rhi
