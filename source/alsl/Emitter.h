// Copyright (c) 2026 bgzsdzzl
// ALSL multi-target emitter (internal to the ALSL subsystem).
#pragma once

#include <aether_lumina_rhi/alsl/ALSL.h>
#include <aether_lumina_rhi/alsl/Ast.h>

#include <string>

namespace aether_lumina_rhi {
namespace alsl_detail {

struct EmitResult {
    bool ok = false;
    std::string output;
    std::string log;
};

// Emit backend-native shading source from a validated AST.
EmitResult emitAst(const AstTranslationUnit& unit, ALSLTarget target,
                   ShaderStage stage, const char* entryPoint) noexcept;

}  // namespace alsl_detail
}  // namespace aether_lumina_rhi
