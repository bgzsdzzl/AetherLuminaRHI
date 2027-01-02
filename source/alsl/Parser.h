// Copyright (c) 2026 bgzsdzzl
// ALSL recursive-descent parser (internal to the ALSL subsystem).
#pragma once

#include <aether_lumina_rhi/alsl/Ast.h>
#include "Lexer.h"

#include <string>
#include <vector>

namespace aether_lumina_rhi {
namespace alsl_detail {

struct ParseOutput {
    bool ok = false;
    AstTranslationUnit unit;
    std::string log;
};

// Parse a token stream into an AST. On failure, ok=false and log holds a
// line-numbered diagnostic.
ParseOutput parseAst(const std::vector<Token>& toks);

// Parse raw source text into an AST.
ParseOutput parseSource(const char* source, size_t sourceSize);

}  // namespace alsl_detail
}  // namespace aether_lumina_rhi
