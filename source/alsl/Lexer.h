// Copyright (c) 2026 bgzsdzzl
// ALSL lexer (internal to the ALSL subsystem).
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace aether_lumina_rhi {
namespace alsl_detail {

enum class TokKind { Ident, Number, String, Punct, Preproc, End };

struct Token {
    TokKind kind = TokKind::End;
    std::string text;
    int line = 1;
    bool spaceBefore = false;
};

bool isIdentStart(char c) noexcept;
bool isIdentPart(char c) noexcept;
bool isDigit(char c) noexcept;
bool isPunct(const Token& t, const char* s) noexcept;
bool isIdent(const Token& t, const char* s) noexcept;
std::string trim(const std::string& s) noexcept;
bool parseInt(const std::string& s, int& value) noexcept;
bool startsWith(const std::string& s, const char* prefix) noexcept;

// On failure, ok=false and the last token carries the diagnostic message.
std::vector<Token> lex(const std::string& src, bool& ok);

}  // namespace alsl_detail
}  // namespace aether_lumina_rhi
