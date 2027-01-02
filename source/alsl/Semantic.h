// Copyright (c) 2026 bgzsdzzl
// ALSL semantic checker and constant folder (internal to the ALSL subsystem).
#pragma once

#include <aether_lumina_rhi/alsl/ALSL.h>
#include <aether_lumina_rhi/alsl/Ast.h>

#include <string>

namespace aether_lumina_rhi {
namespace alsl_detail {

struct SemanticResult {
    bool ok = false;
    std::string log;
};

// Validate types, duplicate names / bindings, intrinsic arity, target features,
// and fold constant numeric expressions in place.
SemanticResult analyzeAst(AstTranslationUnit& unit, ALSLTarget target,
                          ShaderStage stage) noexcept;

}  // namespace alsl_detail
}  // namespace aether_lumina_rhi
